import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type { ClipboardEvent, PointerEvent as ReactPointerEvent } from 'react';
import {
  Camera,
  Check,
  ChevronDown,
  CircleAlert,
  Compass,
  Crop,
  ExternalLink,
  Globe,
  History,
  ImageOff,
  LoaderCircle,
  MessageSquarePlus,
  MessagesSquare,
  Pencil,
  RotateCcw,
  SendHorizontal,
  Sparkles,
  Square,
  Trash2,
  X,
} from 'lucide-react';
import { callHost } from './host';
import type {
  AiConversation,
  AiDraftAttachment,
  AiSendResponse,
  AiTurn,
  GameRecord,
  ModelConfig,
  ModelsListResponse,
} from './host';
import { SafeMarkdown } from './SafeMarkdown';

const MAX_TURN_ATTACHMENTS = 5;

function arrayBufferToBase64(buffer: ArrayBuffer): string {
  const bytes = new Uint8Array(buffer);
  const chunk = 0x8000;
  let binary = '';
  for (let i = 0; i < bytes.length; i += chunk) {
    binary += String.fromCharCode(...bytes.subarray(i, i + chunk));
  }
  return btoa(binary);
}

const PROVIDER_LABELS: Record<string, string> = {
  deepseek: 'DeepSeek',
  glm: '智谱 GLM',
  qwen: '通义千问',
  doubao: '豆包 / 火山方舟',
};

const STAGE_LABELS: Record<string, string> = {
  preparing: '正在读取当前游戏记录…',
  summarizing: '对话较长，正在整理较早对话摘要…',
  searching: '正在联网检索攻略…',
  answering: '正在生成回答…',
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

function modelOptionLabel(item: ModelConfig): string {
  const tags: string[] = [];
  if (item.isDefault) tags.push('默认');
  if (!item.hasCredential) tags.push('无密钥');
  else if (item.verifyStatus === 'no_web_search') tags.push('不支持联网');
  return `${item.name} (${item.model})${tags.length ? ' · ' + tags.join(' / ') : ''}`;
}

export function CompanionAi({
  gameId,
  gameName,
  active,
  passive,
  onOpenSearch,
}: {
  gameId: string;
  gameName: string;
  active: boolean;
  passive: boolean;
  onOpenSearch: () => void;
}) {
  const [models, setModels] = useState<ModelConfig[]>([]);
  const [defaultModelId, setDefaultModelId] = useState('');
  const [modelsLoaded, setModelsLoaded] = useState(false);

  const [conversations, setConversations] = useState<AiConversation[]>([]);
  const [activeConvId, setActiveConvId] = useState('');
  const [turns, setTurns] = useState<AiTurn[]>([]);
  const [loadingList, setLoadingList] = useState(true);
  const [loadingTurns, setLoadingTurns] = useState(false);
  const [recordsCount, setRecordsCount] = useState<number | null>(null);

  const [selectedModelId, setSelectedModelId] = useState('');
  const [draft, setDraft] = useState('');
  const [draftImages, setDraftImages] = useState<AiDraftAttachment[]>([]);
  const [capturing, setCapturing] = useState(false);
  const [sending, setSending] = useState(false);
  const [stopping, setStopping] = useState(false);
  const [error, setError] = useState('');

  const [cropModal, setCropModal] = useState<{ draft: AiDraftAttachment; existingIndex: number | null } | null>(null);
  const [cropRect, setCropRect] = useState<{ x: number; y: number; w: number; h: number } | null>(null);
  const [cropping, setCropping] = useState(false);
  const [lightbox, setLightbox] = useState<{ url: string; width: number; height: number } | null>(null);

  const [menuOpen, setMenuOpen] = useState(false);
  const [renamingId, setRenamingId] = useState('');
  const [renameText, setRenameText] = useState('');
  const [confirmDeleteId, setConfirmDeleteId] = useState('');
  const [deletingId, setDeletingId] = useState('');

  const activeConvIdRef = useRef(activeConvId);
  activeConvIdRef.current = activeConvId;
  const streamEndRef = useRef<HTMLDivElement>(null);
  const streamRef = useRef<HTMLDivElement>(null);
  const composerRef = useRef<HTMLTextAreaElement>(null);
  const menuWrapRef = useRef<HTMLDivElement>(null);
  const cropImgRef = useRef<HTMLImageElement>(null);
  const cropDragRef = useRef<{ startX: number; startY: number; rect: DOMRect } | null>(null);
  const restoredVisionTurnsRef = useRef<Set<string>>(new Set());
  const draftRef = useRef(draft);
  draftRef.current = draft;
  const draftImagesRef = useRef(draftImages);
  draftImagesRef.current = draftImages;
  const autoStickRef = useRef(true);

  const activeConversation = useMemo(
    () => conversations.find(item => item.id === activeConvId) ?? null,
    [conversations, activeConvId],
  );

  const effectiveModelId = useMemo(() => {
    if (selectedModelId && models.some(m => m.id === selectedModelId)) return selectedModelId;
    if (activeConversation?.modelConfigId && models.some(m => m.id === activeConversation.modelConfigId)) {
      return activeConversation.modelConfigId;
    }
    if (defaultModelId && models.some(m => m.id === defaultModelId)) return defaultModelId;
    // Never silently fall back to another paid model when no default is set (Module 10/11 rule).
    return '';
  }, [selectedModelId, activeConversation?.modelConfigId, defaultModelId, models]);

  const effectiveModel = useMemo(
    () => models.find(item => item.id === effectiveModelId) ?? null,
    [models, effectiveModelId],
  );

  const isGenerating = useMemo(
    () => Boolean(activeConversation?.generating || turns.some(t => t.status === 'streaming')),
    [activeConversation?.generating, turns],
  );

  const modelBlockedReason = useMemo(() => {
    if (!modelsLoaded) return '';
    if (models.length === 0) return '尚未配置大模型，请前往主界面「模型配置」添加后再提问。';
    if (!effectiveModel) return '当前未设置默认模型，请在上方下拉框手动选择要使用的模型，或前往主界面「模型配置」设为默认。';
    if (!effectiveModel.hasCredential) return `「${effectiveModel.name}」尚未保存 API 密钥，请前往主界面「模型配置」补充。`;
    if (effectiveModel.verifyStatus === 'no_web_search') {
      return `「${effectiveModel.name}」已被标记为不支持对话内联网检索，请更换其他模型配置。`;
    }
    return '';
  }, [modelsLoaded, models.length, effectiveModel]);

  const loadModels = useCallback(async () => {
    try {
      const response = await callHost<ModelsListResponse>('models.list');
      setModels(response.items);
      setDefaultModelId(response.defaultId);
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setModelsLoaded(true);
    }
  }, []);

  const loadRecordsCount = useCallback(async () => {
    try {
      const list = await callHost<GameRecord[]>('records.list', { id: gameId });
      setRecordsCount(list.length);
    } catch {
      // Non-critical hint only.
    }
  }, [gameId]);

  const loadTurns = useCallback(async (conversationId: string, showSpinner = false) => {
    if (!conversationId) {
      setTurns([]);
      return;
    }
    if (showSpinner) setLoadingTurns(true);
    try {
      const list = await callHost<AiTurn[]>('ai.turns', { gameId, conversationId });
      if (activeConvIdRef.current === conversationId) {
        setTurns(list);
      }
    } catch (reason) {
      if (activeConvIdRef.current === conversationId) setError(errorText(reason));
    } finally {
      if (showSpinner) setLoadingTurns(false);
    }
  }, [gameId]);

  const loadConversations = useCallback(async (preferredId?: string) => {
    try {
      const list = await callHost<AiConversation[]>('ai.conversations', { gameId });
      setConversations(list);
      const targetId = preferredId !== undefined
        ? preferredId
        : (activeConvIdRef.current && list.some(c => c.id === activeConvIdRef.current)
          ? activeConvIdRef.current
          : (list[0]?.id ?? ''));
      setActiveConvId(targetId);
      activeConvIdRef.current = targetId;
      if (targetId) {
        const conv = list.find(c => c.id === targetId);
        if (conv?.modelConfigId) setSelectedModelId(conv.modelConfigId);
        await loadTurns(targetId);
      } else {
        setTurns([]);
      }
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setLoadingList(false);
    }
  }, [gameId, loadTurns]);

  // Initial load per game entry
  useEffect(() => {
    setConversations([]);
    setActiveConvId('');
    activeConvIdRef.current = '';
    setTurns([]);
    setSelectedModelId('');
    setDraft('');
    setDraftImages([]);
    setCropModal(null);
    setCropRect(null);
    setLightbox(null);
    restoredVisionTurnsRef.current.clear();
    setError('');
    setMenuOpen(false);
    setRenamingId('');
    setConfirmDeleteId('');
    setLoadingList(true);
    void Promise.all([loadModels(), loadConversations(), loadRecordsCount()]);
  }, [gameId, loadModels, loadConversations, loadRecordsCount]);

  // Preserve question & screenshots in composer when the latest turn fails with vision_unsupported (ADR 0012).
  useEffect(() => {
    const latest = turns[turns.length - 1];
    if (!latest || latest.status !== 'failed' || latest.errorCode !== 'vision_unsupported') return;
    if (restoredVisionTurnsRef.current.has(latest.id)) return;
    restoredVisionTurnsRef.current.add(latest.id);
    if (draftRef.current.trim() || draftImagesRef.current.length > 0) return;
    setDraft(latest.question);
    if (latest.attachments.length > 0 && activeConvIdRef.current) {
      void callHost<AiDraftAttachment[]>('ai.restoreTurnAttachments', {
        gameId,
        conversationId: activeConvIdRef.current,
        turnId: latest.id,
      }).then(restored => {
        if (restored.length > 0 && draftImagesRef.current.length === 0) {
          setDraftImages(restored.slice(0, MAX_TURN_ATTACHMENTS));
        }
      }).catch(() => { /* User can still retry in-place with persisted attachments */ });
    }
  }, [gameId, turns]);

  // Close crop modal or lightbox with Escape
  useEffect(() => {
    if (!cropModal && !lightbox) return;
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key !== 'Escape') return;
      event.stopPropagation();
      if (lightbox) {
        setLightbox(null);
      } else if (cropModal && !cropping) {
        if (cropModal.existingIndex === null) {
          void callHost('ai.discardDraft', { gameId, draftId: cropModal.draft.draftId }).catch(() => {});
        }
        setCropModal(null);
        setCropRect(null);
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [cropModal, lightbox, cropping, gameId]);

  // Live host events
  useEffect(() => {
    const onAiChanged = (event: Event) => {
      const detail = (event as CustomEvent<{ gameId: string; conversationId: string }>).detail;
      if (detail?.gameId && detail.gameId !== gameId) return;
      void callHost<AiConversation[]>('ai.conversations', { gameId }).then(list => {
        setConversations(list);
        const currentId = activeConvIdRef.current;
        if (currentId && !list.some(item => item.id === currentId)) {
          const fallback = list[0]?.id ?? '';
          setActiveConvId(fallback);
          activeConvIdRef.current = fallback;
          if (fallback) void loadTurns(fallback);
          else setTurns([]);
        } else if (currentId && (!detail?.conversationId || detail.conversationId === currentId)) {
          void loadTurns(currentId);
        }
      }).catch(() => { /* Keep existing state on transient error */ });
    };
    const onModelsChanged = () => { void loadModels(); };
    const onRecordsChanged = (event: Event) => {
      const detail = (event as CustomEvent<{ id: string }>).detail;
      if (!detail?.id || detail.id === gameId) void loadRecordsCount();
    };
    window.addEventListener('gamemate-ai-changed', onAiChanged);
    window.addEventListener('gamemate-models-changed', onModelsChanged);
    window.addEventListener('gamemate-records-changed', onRecordsChanged);
    return () => {
      window.removeEventListener('gamemate-ai-changed', onAiChanged);
      window.removeEventListener('gamemate-models-changed', onModelsChanged);
      window.removeEventListener('gamemate-records-changed', onRecordsChanged);
    };
  }, [gameId, loadModels, loadTurns, loadRecordsCount]);

  // Close conversation switcher popover when clicking outside or pressing Escape
  useEffect(() => {
    if (!menuOpen) return;
    const onPointerDown = (event: PointerEvent) => {
      if (menuWrapRef.current && !menuWrapRef.current.contains(event.target as Node)) {
        setMenuOpen(false);
        setRenamingId('');
        setConfirmDeleteId('');
      }
    };
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.key === 'Escape') {
        setMenuOpen(false);
        setRenamingId('');
        setConfirmDeleteId('');
      }
    };
    window.addEventListener('pointerdown', onPointerDown);
    window.addEventListener('keydown', onKeyDown);
    return () => {
      window.removeEventListener('pointerdown', onPointerDown);
      window.removeEventListener('keydown', onKeyDown);
    };
  }, [menuOpen]);

  // Keep stream scrolled to bottom when user stays near the bottom during streaming
  useEffect(() => {
    if (!active || !autoStickRef.current) return;
    streamEndRef.current?.scrollIntoView({ block: 'end' });
  }, [active, turns]);

  function handleStreamScroll() {
    const el = streamRef.current;
    if (!el) return;
    autoStickRef.current = el.scrollHeight - el.scrollTop - el.clientHeight < 64;
  }

  async function selectConversation(conv: AiConversation) {
    setMenuOpen(false);
    setRenamingId('');
    setConfirmDeleteId('');
    setError('');
    setActiveConvId(conv.id);
    activeConvIdRef.current = conv.id;
    setSelectedModelId(conv.modelConfigId || defaultModelId || '');
    autoStickRef.current = true;
    await loadTurns(conv.id, true);
  }

  async function createNewConversation() {
    setError('');
    setMenuOpen(false);
    setRenamingId('');
    setConfirmDeleteId('');
    try {
      const created = await callHost<AiConversation>('ai.create', {
        gameId,
        ...(effectiveModelId ? { modelConfigId: effectiveModelId } : {}),
      });
      setConversations(prev => [created, ...prev.filter(item => item.id !== created.id)]);
      setActiveConvId(created.id);
      activeConvIdRef.current = created.id;
      setTurns([]);
      composerRef.current?.focus();
    } catch (reason) {
      setError(errorText(reason));
    }
  }

  async function submitRename(convId: string) {
    const trimmed = renameText.trim();
    if (!trimmed) return;
    setError('');
    try {
      const updated = await callHost<AiConversation>('ai.rename', {
        gameId,
        conversationId: convId,
        title: trimmed,
      });
      setConversations(prev => prev.map(item => (item.id === convId ? updated : item)));
      setRenamingId('');
    } catch (reason) {
      setError(errorText(reason));
    }
  }

  async function deleteConversation(convId: string) {
    setDeletingId(convId);
    setError('');
    try {
      await callHost('ai.deleteConversation', { gameId, conversationId: convId });
      const remaining = conversations.filter(item => item.id !== convId);
      setConversations(remaining);
      setConfirmDeleteId('');
      if (activeConvIdRef.current === convId) {
        const next = remaining[0];
        const nextId = next?.id ?? '';
        setActiveConvId(nextId);
        activeConvIdRef.current = nextId;
        if (nextId) await loadTurns(nextId, true);
        else setTurns([]);
      }
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setDeletingId('');
    }
  }

  async function handleModelChange(nextModelId: string) {
    setSelectedModelId(nextModelId);
    setError('');
    if (activeConvId) {
      try {
        await callHost('ai.selectModel', {
          gameId,
          conversationId: activeConvId,
          modelConfigId: nextModelId,
        });
        setConversations(prev => prev.map(c => (c.id === activeConvId ? { ...c, modelConfigId: nextModelId } : c)));
      } catch (reason) {
        setError(errorText(reason));
      }
    }
  }

  async function handleCaptureScreen() {
    if (capturing || sending || isGenerating || passive) return;
    if (draftImages.length >= MAX_TURN_ATTACHMENTS) {
      setError(`单轮提问最多附带 ${MAX_TURN_ATTACHMENTS} 张截图，请先移除部分截图后再截取。`);
      return;
    }
    setCapturing(true);
    setError('');
    try {
      const captured = await callHost<AiDraftAttachment>('ai.captureScreen', { gameId });
      setCropRect(null);
      setCropModal({ draft: captured, existingIndex: null });
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setCapturing(false);
    }
  }

  async function handleComposerPaste(event: ClipboardEvent<HTMLTextAreaElement>) {
    if (passive || sending || isGenerating) return;
    const items = event.clipboardData?.items;
    if (!items) return;
    const files: File[] = [];
    for (let i = 0; i < items.length; ++i) {
      if (items[i].kind === 'file' && items[i].type.startsWith('image/')) {
        const file = items[i].getAsFile();
        if (file) files.push(file);
      }
    }
    if (files.length === 0) return;
    event.preventDefault();
    const slots = MAX_TURN_ATTACHMENTS - draftImagesRef.current.length;
    if (slots <= 0) {
      setError(`单轮提问最多附带 ${MAX_TURN_ATTACHMENTS} 张截图，请先移除部分截图再粘贴。`);
      return;
    }
    setCapturing(true);
    setError('');
    try {
      const toAdd = files.slice(0, slots);
      const staged: AiDraftAttachment[] = [];
      for (const file of toAdd) {
        const buffer = await file.arrayBuffer();
        const dataBase64 = arrayBufferToBase64(buffer);
        const item = await callHost<AiDraftAttachment>('ai.stageImage', { gameId, dataBase64 });
        staged.push(item);
      }
      if (staged.length > 0) {
        setDraftImages(prev => [...prev, ...staged].slice(0, MAX_TURN_ATTACHMENTS));
      }
      if (files.length > slots) {
        setError(`单轮最多附带 ${MAX_TURN_ATTACHMENTS} 张截图，已添加前 ${slots} 张。`);
      }
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setCapturing(false);
    }
  }

  function handleRemoveDraft(index: number) {
    const target = draftImages[index];
    setDraftImages(prev => prev.filter((_, i) => i !== index));
    if (target) {
      void callHost('ai.discardDraft', { gameId, draftId: target.draftId }).catch(() => {});
    }
  }

  function handleCancelCrop() {
    if (!cropModal || cropping) return;
    if (cropModal.existingIndex === null) {
      void callHost('ai.discardDraft', { gameId, draftId: cropModal.draft.draftId }).catch(() => {});
    }
    setCropModal(null);
    setCropRect(null);
  }

  function handleUseFullImage() {
    if (!cropModal || cropping) return;
    if (cropModal.existingIndex === null) {
      setDraftImages(prev => [...prev, cropModal.draft].slice(0, MAX_TURN_ATTACHMENTS));
    }
    setCropModal(null);
    setCropRect(null);
    composerRef.current?.focus();
  }

  async function handleApplyCrop() {
    if (!cropModal || !cropRect || cropping) return;
    const img = cropImgRef.current;
    if (!img || img.clientWidth <= 0 || img.clientHeight <= 0) return;
    const scaleX = cropModal.draft.width / img.clientWidth;
    const scaleY = cropModal.draft.height / img.clientHeight;
    const x = Math.max(0, Math.round(cropRect.x * scaleX));
    const y = Math.max(0, Math.round(cropRect.y * scaleY));
    const width = Math.min(cropModal.draft.width - x, Math.round(cropRect.w * scaleX));
    const height = Math.min(cropModal.draft.height - y, Math.round(cropRect.h * scaleY));
    if (width < 16 || height < 16) {
      setError('裁剪区域过小，请框选更大区域或直接使用全图。');
      return;
    }
    setCropping(true);
    setError('');
    try {
      const cropped = await callHost<AiDraftAttachment>('ai.cropDraft', {
        gameId,
        draftId: cropModal.draft.draftId,
        x,
        y,
        width,
        height,
      });
      void callHost('ai.discardDraft', { gameId, draftId: cropModal.draft.draftId }).catch(() => {});
      if (cropModal.existingIndex === null) {
        setDraftImages(prev => [...prev, cropped].slice(0, MAX_TURN_ATTACHMENTS));
      } else {
        const idx = cropModal.existingIndex;
        setDraftImages(prev => prev.map((item, i) => (i === idx ? cropped : item)));
      }
      setCropModal(null);
      setCropRect(null);
      composerRef.current?.focus();
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setCropping(false);
    }
  }

  function handleCropPointerDown(event: ReactPointerEvent<HTMLDivElement>) {
    const img = cropImgRef.current;
    if (!img || event.button !== 0) return;
    const rect = img.getBoundingClientRect();
    const x = Math.max(0, Math.min(rect.width, event.clientX - rect.left));
    const y = Math.max(0, Math.min(rect.height, event.clientY - rect.top));
    cropDragRef.current = { startX: x, startY: y, rect };
    event.currentTarget.setPointerCapture(event.pointerId);
    setCropRect({ x, y, w: 0, h: 0 });
  }

  function handleCropPointerMove(event: ReactPointerEvent<HTMLDivElement>) {
    const drag = cropDragRef.current;
    if (!drag) return;
    const cx = Math.max(0, Math.min(drag.rect.width, event.clientX - drag.rect.left));
    const cy = Math.max(0, Math.min(drag.rect.height, event.clientY - drag.rect.top));
    const x = Math.min(drag.startX, cx);
    const y = Math.min(drag.startY, cy);
    setCropRect({ x, y, w: Math.abs(cx - drag.startX), h: Math.abs(cy - drag.startY) });
  }

  function handleCropPointerUp(event: ReactPointerEvent<HTMLDivElement>) {
    if (!cropDragRef.current) return;
    cropDragRef.current = null;
    if (event.currentTarget.hasPointerCapture(event.pointerId)) {
      event.currentTarget.releasePointerCapture(event.pointerId);
    }
    setCropRect(prev => (prev && (prev.w < 8 || prev.h < 8) ? null : prev));
  }

  async function handleSend() {
    const question = draft.trim();
    if ((!question && draftImages.length === 0) || sending || capturing || isGenerating || !!modelBlockedReason || passive) return;
    setSending(true);
    setError('');
    autoStickRef.current = true;
    try {
      const draftIds = draftImages.map(item => item.draftId);
      const response = await callHost<AiSendResponse>('ai.send', {
        gameId,
        question,
        ...(draftIds.length > 0 ? { draftIds } : {}),
        ...(activeConvId ? { conversationId: activeConvId } : {}),
        ...(effectiveModelId ? { modelConfigId: effectiveModelId } : {}),
      });
      setDraft('');
      setDraftImages([]);
      setActiveConvId(response.conversation.id);
      activeConvIdRef.current = response.conversation.id;
      setConversations(prev => [response.conversation, ...prev.filter(item => item.id !== response.conversation.id)]);
      setTurns(prev => [...prev.filter(t => t.id !== response.turn.id), response.turn]);
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setSending(false);
    }
  }

  async function handleRetry(turn: AiTurn, forceWebSearch = false) {
    if (!activeConvId || sending || isGenerating || !!modelBlockedReason || passive) return;
    setError('');
    autoStickRef.current = true;
    try {
      const response = await callHost<AiSendResponse>('ai.retry', {
        gameId,
        conversationId: activeConvId,
        turnId: turn.id,
        ...(effectiveModelId ? { modelConfigId: effectiveModelId } : {}),
        ...(forceWebSearch ? { forceWebSearch: true } : {}),
      });
      setConversations(prev => [response.conversation, ...prev.filter(item => item.id !== response.conversation.id)]);
      setTurns(prev => prev.map(item => (item.id === response.turn.id ? response.turn : item)));
    } catch (reason) {
      setError(errorText(reason));
    }
  }

  async function handleEditReask(turn: AiTurn) {
    setDraft(turn.question);
    if (turn.attachments.length > 0 && activeConvId) {
      try {
        const restored = await callHost<AiDraftAttachment[]>('ai.restoreTurnAttachments', {
          gameId,
          conversationId: activeConvId,
          turnId: turn.id,
        });
        if (restored.length > 0) setDraftImages(restored.slice(0, MAX_TURN_ATTACHMENTS));
      } catch (reason) {
        setError(errorText(reason));
      }
    }
    composerRef.current?.focus();
  }

  async function handleStop() {
    if (!activeConvId || stopping) return;
    setStopping(true);
    setError('');
    try {
      await callHost<{ stopped: boolean }>('ai.stop', { gameId, conversationId: activeConvId });
    } catch (reason) {
      setError(errorText(reason));
    } finally {
      setStopping(false);
    }
  }

  async function handleOpenSource(url: string) {
    if (passive) return;
    setError('');
    try {
      await callHost<{ opened: boolean }>('ai.openSource', { gameId, url });
      onOpenSearch();
    } catch (reason) {
      setError(errorText(reason));
    }
  }

  return (
    <section className="companion-ai" aria-label="AI 问答" hidden={!active} data-entry-id={gameId}>
      {!passive && (
        <div className="ai-subbar">
          <div className="ai-conv-menu-wrap" ref={menuWrapRef}>
            <button
              type="button"
              className="ai-conv-trigger"
              aria-expanded={menuOpen}
              aria-haspopup="dialog"
              title={activeConversation ? activeConversation.title : '对话列表'}
              onClick={() => {
                setMenuOpen(open => !open);
                setRenamingId('');
                setConfirmDeleteId('');
              }}
            >
              {activeConversation?.generating ? <LoaderCircle size={13} className="spin" /> : <MessagesSquare size={13} />}
              <span className="ai-conv-trigger-title">{activeConversation?.title || '新对话'}</span>
              <ChevronDown size={12} />
            </button>

            {menuOpen && (
              <div className="ai-conv-popover" role="dialog" aria-label="对话列表">
                <div className="ai-conv-popover-head">
                  <span>本游戏对话 ({conversations.length})</span>
                  <button type="button" className="text-button ai-new-inline" onClick={() => { void createNewConversation(); }}>
                    <MessageSquarePlus size={13} />新对话
                  </button>
                </div>

                {conversations.length === 0 ? (
                  <p className="ai-conv-empty">发送第一条提问后会自动保存对话。</p>
                ) : (
                  <ul className="ai-conv-list">
                    {conversations.map(conv => (
                      <li key={conv.id} className={'ai-conv-item' + (conv.id === activeConvId ? ' active' : '')} data-conversation-id={conv.id}>
                        {renamingId === conv.id ? (
                          <form
                            className="ai-conv-rename-form"
                            onSubmit={event => {
                              event.preventDefault();
                              void submitRename(conv.id);
                            }}
                          >
                            <input
                              aria-label="重命名对话"
                              value={renameText}
                              maxLength={80}
                              autoFocus
                              onChange={event => setRenameText(event.target.value)}
                              onKeyDown={event => {
                                if (event.key === 'Enter' && (event.nativeEvent.isComposing || event.keyCode === 229)) {
                                  event.preventDefault();
                                  return;
                                }
                                if (event.key === 'Escape') {
                                  event.stopPropagation();
                                  setRenamingId('');
                                }
                              }}
                            />
                            <button type="submit" className="icon-button" aria-label="保存名称" disabled={!renameText.trim()}><Check size={13} /></button>
                            <button type="button" className="icon-button" aria-label="取消重命名" onClick={() => setRenamingId('')}><X size={13} /></button>
                          </form>
                        ) : confirmDeleteId === conv.id ? (
                          <div className="ai-conv-delete-confirm">
                            <span>{conv.generating ? '删除并中断当前生成？' : '删除这组对话？无法恢复。'}</span>
                            <div>
                              <button type="button" className="secondary-button" disabled={deletingId === conv.id} onClick={() => setConfirmDeleteId('')}>取消</button>
                              <button type="button" className="danger-button" disabled={deletingId === conv.id} onClick={() => { void deleteConversation(conv.id); }}>
                                {deletingId === conv.id ? <LoaderCircle size={12} className="spin" /> : '确认删除'}
                              </button>
                            </div>
                          </div>
                        ) : (
                          <>
                            <button type="button" className="ai-conv-select" onClick={() => { void selectConversation(conv); }}>
                              <span className="ai-conv-title">
                                {conv.generating && <LoaderCircle size={11} className="spin" />}
                                <span>{conv.title}</span>
                              </span>
                              <small>{conv.turnCount} 轮{conv.updatedAt ? ' · ' + formatShortTime(conv.updatedAt) : ''}</small>
                            </button>
                            <div className="ai-conv-actions">
                              <button
                                type="button"
                                className="icon-button"
                                aria-label={'重命名对话：' + conv.title}
                                title="重命名"
                                onClick={() => {
                                  setRenamingId(conv.id);
                                  setRenameText(conv.title);
                                  setConfirmDeleteId('');
                                }}
                              >
                                <Pencil size={12} />
                              </button>
                              <button
                                type="button"
                                className="icon-button danger-icon"
                                aria-label={'删除对话：' + conv.title}
                                title="删除对话"
                                onClick={() => {
                                  setConfirmDeleteId(conv.id);
                                  setRenamingId('');
                                }}
                              >
                                <Trash2 size={12} />
                              </button>
                            </div>
                          </>
                        )}
                      </li>
                    ))}
                  </ul>
                )}
              </div>
            )}
          </div>

          <button
            type="button"
            className="icon-button ai-subbar-new"
            aria-label="新建对话"
            title="新建对话"
            onClick={() => { void createNewConversation(); }}
          >
            <MessageSquarePlus size={14} />
          </button>

          <div className="ai-model-select-wrap">
            <select
              className="ai-model-select"
              aria-label="选择问答模型"
              value={effectiveModelId}
              disabled={models.length === 0 || isGenerating}
              onChange={event => { void handleModelChange(event.target.value); }}
            >
              {models.length === 0 ? (
                <option value="">未配置模型</option>
              ) : (
                <>
                  {!effectiveModelId && <option value="" disabled>请选择模型…</option>}
                  {models.map(item => (
                    <option key={item.id} value={item.id}>
                      {modelOptionLabel(item)}
                    </option>
                  ))}
                </>
              )}
            </select>
            <ChevronDown size={12} aria-hidden="true" />
          </div>
        </div>
      )}

      {error && (
        <div className="ai-inline-banner error" role="alert">
          <CircleAlert size={14} />
          <span>{error}</span>
          <button type="button" className="icon-button" aria-label="关闭提示" onClick={() => setError('')}><X size={13} /></button>
        </div>
      )}

      {!error && modelBlockedReason && !passive && (
        <div className="ai-inline-banner warn" role="status">
          <CircleAlert size={14} />
          <span>{modelBlockedReason}</span>
        </div>
      )}

      <div className="ai-stream" ref={streamRef} onScroll={handleStreamScroll}>
        {loadingList || loadingTurns ? (
          <div className="ai-empty-state" role="status">
            <LoaderCircle size={20} className="spin" />
            <p>正在加载对话…</p>
          </div>
        ) : turns.length === 0 ? (
          <div className="ai-empty-state">
            <Sparkles size={22} className="companion-ai-icon" />
            <h3>关于「{gameName}」，想问什么？</h3>
            <p>每次提问会自动附带当前游戏的完整待办与备忘录；涉及攻略自动联网检索并附真实来源，查询本机记录则直接作答。</p>
            {recordsCount === 0 && (
              <p className="ai-empty-records-hint">当前游戏暂无待办或备忘录，你仍可直接提问，AI 会结合游戏名称与实时攻略解答。</p>
            )}
          </div>
        ) : (
          <div className="ai-turns">
            {activeConversation?.hasSummary && (
              <div className="ai-summary-notice" role="status">
                <History size={12} />
                <span>已自动整理较早对话摘要以保持上下文精简，完整历史记录仍完整保留。</span>
              </div>
            )}
            {turns.map(turn => {
              const stageText = STAGE_LABELS[turn.stage] || '正在处理…';
              const showProgress = turn.status === 'streaming' && !turn.answer;
              const isLocalOnly = turn.status === 'completed' && turn.sources.length === 0;
              return (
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
                      {turn.status === 'streaming' && (
                        <span className="ai-turn-badge streaming"><LoaderCircle size={11} className="spin" />生成中</span>
                      )}
                      {turn.status === 'interrupted' && (
                        <span className="ai-turn-badge interrupted">已中断</span>
                      )}
                      {turn.status === 'failed' && (
                        <span className="ai-turn-badge failed">未完成</span>
                      )}
                      {turn.skippedHistoryImages && (
                        <span className="ai-turn-badge history-images-skipped" title="当前纯文本模型仅读取历史文字，不回看旧截图">
                          <ImageOff size={10} />未回看旧截图
                        </span>
                      )}
                      {isLocalOnly && (
                        <span className="ai-turn-badge local-only" title="本轮未触发外部联网，基于当前游戏记录与模型知识回答">未联网</span>
                      )}
                      {isLocalOnly && !passive && (
                        <button
                          type="button"
                          className="ai-reask-web-btn"
                          disabled={isGenerating || sending || !!modelBlockedReason}
                          title="要求模型重新执行联网检索并附带外部来源"
                          onClick={() => { void handleRetry(turn, true); }}
                        >
                          <Globe size={11} />联网重答
                        </button>
                      )}
                    </header>

                    {turn.skippedHistoryImages && (
                      <p className="ai-history-skip-note" role="status">
                        <ImageOff size={11} />当前纯文本模型仅读取历史文字，不回看旧截图。
                      </p>
                    )}

                    {showProgress && (
                      <div className="ai-stage-row" role="status">
                        <LoaderCircle size={14} className="spin" />
                        <span>{stageText}</span>
                      </div>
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
                        onOpenVerifiedLink={passive ? undefined : url => { void handleOpenSource(url); }}
                      />
                    )}

                    {turn.status === 'streaming' && turn.answer && (
                      <div className="ai-streaming-tail" role="status">
                        <LoaderCircle size={12} className="spin" />
                        <span>{turn.sources.length > 0 ? '正在结合来源生成回答…' : '正在生成回答…'}</span>
                      </div>
                    )}

                    {turn.sources.length > 0 && (
                      <div className="ai-sources" aria-label="来源引用">
                        <span className="ai-sources-label"><Globe size={11} />来源 ({turn.sources.length})</span>
                        <div className="ai-sources-list">
                          {turn.sources.map((source, idx) => (
                            <button
                              key={source.url + '-' + idx}
                              type="button"
                              className="ai-source-chip"
                              disabled={passive}
                              title={source.url}
                              onClick={() => { void handleOpenSource(source.url); }}
                            >
                              <Compass size={11} />
                              <span>{source.title || source.url}</span>
                              <ExternalLink size={10} />
                            </button>
                          ))}
                        </div>
                      </div>
                    )}

                    {(turn.status === 'failed' || turn.status === 'interrupted') && (
                      <div className="ai-turn-error" role={turn.status === 'failed' ? 'alert' : 'status'}>
                        <p><CircleAlert size={13} />{turn.errorMessage || (turn.status === 'interrupted' ? '本次回答已中断。' : '本次提问未能完成。')}</p>
                        {!passive && (
                          <div className="ai-turn-error-actions">
                            <button
                              type="button"
                              className="secondary-button ai-small-btn"
                              disabled={isGenerating || sending || !!modelBlockedReason}
                              onClick={() => { void handleRetry(turn); }}
                            >
                              <RotateCcw size={12} />重试
                            </button>
                            <button
                              type="button"
                              className="text-button ai-small-btn"
                              disabled={sending}
                              onClick={() => { void handleEditReask(turn); }}
                            >
                              编辑重问
                            </button>
                          </div>
                        )}
                      </div>
                    )}
                  </div>
                </article>
              );
            })}
          </div>
        )}
        <div ref={streamEndRef} />
      </div>

      {!passive && (
        <div className="ai-composer-wrap">
          {draftImages.length > 0 && (
            <div className="ai-draft-tray" aria-label="待发送截图">
              <div className="ai-draft-list">
                {draftImages.map((item, idx) => (
                  <div key={item.draftId} className="ai-draft-item" data-draft-id={item.draftId}>
                    <button
                      type="button"
                      className="ai-draft-thumb"
                      title={`预览或重新裁剪 (${item.width}×${item.height})`}
                      onClick={() => {
                        setCropRect(null);
                        setCropModal({ draft: item, existingIndex: idx });
                      }}
                    >
                      <img src={item.url} alt={`待发送截图 ${idx + 1}`} />
                    </button>
                    <button
                      type="button"
                      className="ai-draft-remove"
                      aria-label={`移除第 ${idx + 1} 张截图`}
                      onClick={() => handleRemoveDraft(idx)}
                    >
                      <X size={10} />
                    </button>
                  </div>
                ))}
              </div>
              <span className="ai-draft-count">{draftImages.length}/{MAX_TURN_ATTACHMENTS}</span>
            </div>
          )}

          <form
            className="ai-composer"
            onSubmit={event => {
              event.preventDefault();
              if (isGenerating) void handleStop();
              else void handleSend();
            }}
          >
            <button
              type="button"
              className="icon-button ai-capture-btn"
              aria-label="截取游戏画面"
              title={draftImages.length >= MAX_TURN_ATTACHMENTS ? `已达单轮 ${MAX_TURN_ATTACHMENTS} 张截图上限` : '截取游戏画面（支持预览裁剪；也可 Ctrl+V 粘贴截图）'}
              disabled={capturing || sending || isGenerating || draftImages.length >= MAX_TURN_ATTACHMENTS}
              onClick={() => { void handleCaptureScreen(); }}
            >
              {capturing ? <LoaderCircle size={15} className="spin" /> : <Camera size={15} />}
            </button>
            <textarea
              ref={composerRef}
              className="ai-composer-input"
              aria-label="输入 AI 提问"
              rows={2}
              placeholder={modelBlockedReason ? '请先在主界面配置可用的联网大模型…' : '提问攻略、配装或结合截图分析…（可点击截图或 Ctrl+V 贴图，Enter 发送）'}
              value={draft}
              disabled={sending}
              onChange={event => setDraft(event.target.value)}
              onPaste={event => { void handleComposerPaste(event); }}
              onKeyDown={event => {
                if (event.nativeEvent.isComposing || event.keyCode === 229) return;
                if (event.key === 'Enter' && !event.shiftKey) {
                  event.preventDefault();
                  if (!isGenerating) void handleSend();
                }
              }}
            />
            {isGenerating ? (
              <button
                type="button"
                className="danger-button ai-send-btn"
                disabled={stopping}
                onClick={() => { void handleStop(); }}
              >
                {stopping ? <LoaderCircle size={14} className="spin" /> : <Square size={13} />}
                <span>停止生成</span>
              </button>
            ) : (
              <button
                type="submit"
                className="primary-button ai-send-btn"
                disabled={sending || capturing || (!draft.trim() && draftImages.length === 0) || !!modelBlockedReason}
              >
                {sending ? <LoaderCircle size={14} className="spin" /> : <SendHorizontal size={14} />}
                <span>发送</span>
              </button>
            )}
          </form>
        </div>
      )}

      {cropModal && !passive && (
        <div className="ai-crop-modal" role="dialog" aria-modal="true" aria-label="截图预览与裁剪">
          <header className="ai-crop-head">
            <div className="ai-crop-title">
              <Crop size={14} />
              <span>截图预览与裁剪</span>
              <small>{cropModal.draft.width} × {cropModal.draft.height}</small>
            </div>
            <button type="button" className="icon-button" aria-label="取消截图" disabled={cropping} onClick={handleCancelCrop}>
              <X size={14} />
            </button>
          </header>

          <div className="ai-crop-stage">
            <div
              className="ai-crop-canvas-wrap"
              onPointerDown={handleCropPointerDown}
              onPointerMove={handleCropPointerMove}
              onPointerUp={handleCropPointerUp}
            >
              <img
                ref={cropImgRef}
                src={cropModal.draft.url}
                alt="待裁剪游戏截图"
                draggable={false}
              />
              {cropRect && cropRect.w >= 4 && cropRect.h >= 4 && (
                <div
                  className="ai-crop-rect"
                  style={{
                    left: `${cropRect.x}px`,
                    top: `${cropRect.y}px`,
                    width: `${cropRect.w}px`,
                    height: `${cropRect.h}px`,
                  }}
                />
              )}
            </div>
          </div>

          <footer className="ai-crop-foot">
            <span className="ai-crop-hint">
              {cropRect ? '已框选区域，可重新拖拽或直接应用裁剪' : '在画面上按住鼠标左键拖拽可框选裁剪区域'}
            </span>
            <div className="ai-crop-actions">
              {cropRect && (
                <button type="button" className="text-button ai-small-btn" disabled={cropping} onClick={() => setCropRect(null)}>
                  清除框选
                </button>
              )}
              <button type="button" className="secondary-button ai-small-btn" disabled={cropping} onClick={handleCancelCrop}>
                取消
              </button>
              <button
                type="button"
                className={(cropRect ? 'secondary-button' : 'primary-button') + ' ai-small-btn ai-crop-full-btn'}
                disabled={cropping}
                onClick={handleUseFullImage}
              >
                {cropModal.existingIndex === null ? '直接使用全图' : '保持原图'}
              </button>
              {cropRect && (
                <button
                  type="button"
                  className="primary-button ai-small-btn ai-crop-apply-btn"
                  disabled={cropping}
                  onClick={() => { void handleApplyCrop(); }}
                >
                  {cropping ? <LoaderCircle size={12} className="spin" /> : <Crop size={12} />}
                  {cropModal.existingIndex === null ? '应用裁剪并添加' : '应用裁剪'}
                </button>
              )}
            </div>
          </footer>
        </div>
      )}

      {lightbox && (
        <div
          className="ai-lightbox-modal"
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
