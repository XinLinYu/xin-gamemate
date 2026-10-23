import { useEffect, useSyncExternalStore } from 'react';
import { callHost, HostError } from './host';
import type { GameRecord } from './host';

interface Draft { value: GameRecord; saving: boolean; error: string; conflict: boolean }
interface RecordState { records: GameRecord[]; drafts: Record<string, Draft>; loaded: boolean; removed: boolean; error: string }
const message = (reason: unknown) => reason instanceof Error ? reason.message : '记录未能保存，请重试。';
const sameContent = (a: GameRecord, b: GameRecord) => a.title === b.title && a.body === b.body && a.completed === b.completed;

// One entry controller survives closing its editor or changing companion pages.
// Writes are serialized per record; native revisions arbitrate between windows.
class Records {
  state: RecordState = { records: [], drafts: {}, loaded: false, removed: false, error: '' };
  listeners = new Set<() => void>();
  reading = 0;
  writing = new Set<string>();
  composing = new Set<string>();
  id: string;
  constructor(id: string) { this.id = id; }
  snapshot = () => this.state;
  subscribe = (listener: () => void) => { this.listeners.add(listener); return () => { this.listeners.delete(listener); }; };
  publish(patch: Partial<RecordState>) { this.state = { ...this.state, ...patch }; this.listeners.forEach(listener => listener()); }
  draft(id: string, draft?: Draft) {
    const drafts = { ...this.state.drafts };
    if (draft) drafts[id] = draft; else delete drafts[id];
    this.publish({ drafts });
  }
  async load() {
    if (this.state.removed) return;
    const reading = ++this.reading;
    try {
      const records = await callHost<GameRecord[]>('records.list', { id: this.id });
      if (reading === this.reading) this.publish({ records, loaded: true, error: '' });
    } catch (reason) { if (reading === this.reading) this.publish({ error: message(reason) }); }
  }
  all() {
    return [...this.state.records.map(record => this.state.drafts[record.id]?.value ?? record),
      ...Object.values(this.state.drafts).filter(draft => !this.state.records.some(record => record.id === draft.value.id)).map(draft => draft.value)];
  }
  create(kind: GameRecord['kind'], title = '') {
    if (this.state.removed) return '';
    const record: GameRecord = { id: crypto.randomUUID(), kind, title, body: '', completed: false, revision: 0 };
    this.draft(record.id, { value: record, saving: false, error: '', conflict: false });
    if (title.trim()) void this.save(record.id);
    return record.id;
  }
  edit(id: string, patch: Partial<Pick<GameRecord, 'title' | 'body' | 'completed'>>, save = true) {
    if (this.state.removed) return;
    const previous = this.state.drafts[id];
    const value = previous?.value ?? this.state.records.find(record => record.id === id);
    if (!value) return;
    if (save) this.composing.delete(id); else this.composing.add(id);
    this.draft(id, { value: { ...value, ...patch }, saving: previous?.saving ?? false, error: previous?.conflict ? previous.error : '', conflict: previous?.conflict ?? false });
    if (save && !previous?.conflict) void this.save(id);
  }
  async save(id: string) {
    this.composing.delete(id);
    if (this.writing.has(id) || this.state.drafts[id]?.conflict) return;
    this.writing.add(id);
    try {
      while (this.state.drafts[id] && !this.composing.has(id)) {
        const draft = this.state.drafts[id];
        const value = draft.value;
        if (!value.title.trim() && !value.body.trim() && value.revision === 0) break;
        if (new TextEncoder().encode(value.title + value.body).length > 49152) {
          this.draft(id, { ...draft, saving: false, error: '这条记录超过 48 KiB，请拆成多条记录后保存。' }); break;
        }
        this.draft(id, { ...draft, saving: true, error: '' });
        try {
          const { id: recordId, ...fields } = value;
          const params = { id: this.id, recordId, ...fields };
          if (new TextEncoder().encode(JSON.stringify({ version: 1, method: 'records.save', params })).length > 65536) throw new Error('这条记录超出单次保存容量，请拆成多条记录后保存。');
          const saved = await callHost<GameRecord>('records.save', params);
          if (this.state.removed) break;
          ++this.reading;
          this.publish({ records: this.state.records.some(record => record.id === id) ? this.state.records.map(record => record.id === id ? saved : record) : [...this.state.records, saved] });
          const latest = this.state.drafts[id];
          if (!latest || sameContent(latest.value, value)) this.draft(id);
          else this.draft(id, { ...latest, value: { ...latest.value, revision: saved.revision }, saving: false });
        } catch (reason) {
          const latest = this.state.drafts[id];
          if (latest) this.draft(id, { ...latest, saving: false, error: message(reason), conflict: reason instanceof HostError && reason.code === 409 });
          await this.load();
          break;
        }
      }
    } finally { this.writing.delete(id); }
  }
  discard(id: string) { this.composing.delete(id); this.draft(id); }
  forget() {
    ++this.reading;
    this.composing.clear();
    this.publish({ records: [], drafts: {}, loaded: false, removed: true, error: '该游戏已被移除，记录已清空。' });
  }
  replaceWithDraft(id: string) {
    const draft = this.state.drafts[id];
    if (!draft) return id;
    const current = this.state.records.find(record => record.id === id);
    const value = { ...draft.value, id: current ? id : crypto.randomUUID(), revision: current?.revision ?? 0 };
    this.draft(id);
    this.draft(value.id, { value, saving: false, error: '', conflict: false });
    void this.save(value.id);
    return value.id;
  }
  async remove(id: string) {
    if (this.writing.has(id)) return;
    const value = this.state.drafts[id]?.value ?? this.state.records.find(record => record.id === id);
    if (!value) return;
    if (value.revision) await callHost('records.remove', { id: this.id, recordId: id, revision: value.revision });
    ++this.reading;
    this.publish({ records: this.state.records.filter(record => record.id !== id) });
    this.discard(id);
  }
}

const stores = new Map<string, Records>();
window.addEventListener('gamemate-records-changed', event => {
  const { id, removed } = (event as CustomEvent<{ id: string; removed: boolean }>).detail;
  const store = stores.get(id);
  if (removed) store?.forget(); else void store?.load();
});
window.addEventListener('focus', () => { stores.forEach(store => { if (store.listeners.size) void store.load(); }); });

export function useRecords(id: string) {
  let store = stores.get(id);
  if (!store) { store = new Records(id); stores.set(id, store); }
  const state = useSyncExternalStore(store.subscribe, store.snapshot);
  useEffect(() => { void store.load(); }, [store]);
  return { store, state, records: store.all() };
}
