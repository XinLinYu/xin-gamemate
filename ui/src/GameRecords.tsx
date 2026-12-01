import { useEffect, useRef, useState } from 'react';
import { ArrowLeft, Check, ChevronDown, CircleAlert, FileText, ListTodo, LoaderCircle, Plus, Trash2 } from 'lucide-react';
import type { GameRecord } from './host';
import { useRecords } from './records';

const recordTitle = (record: GameRecord) => (record.title.trim() || record.body.split('\n').find(line => line.trim()) || '未命名备忘录').slice(0, 100);

export function GameRecords({ gameId, passive = false }: { gameId: string; passive?: boolean }) {
  const { store, state, records } = useRecords(gameId);
  const [selected, setSelected] = useState('');
  const [todo, setTodo] = useState('');
  const [confirmDelete, setConfirmDelete] = useState(false);
  const [deleting, setDeleting] = useState(false);
  const [deleteError, setDeleteError] = useState('');
  const [justSaved, setJustSaved] = useState(false);
  const todoInput = useRef<HTMLInputElement>(null);
  const deleteButton = useRef<HTMLButtonElement>(null);
  const hadDrafts = useRef(false);
  const record = records.find(item => item.id === selected);
  const draft = state.drafts[selected];
  const unsaved = Object.values(state.drafts).filter(item => item.error || item.conflict).length;
  const pending = Object.keys(state.drafts).length;
  const saving = Object.values(state.drafts).some(item => item.saving);
  const completed = records.filter(item => item.kind === 'todo' && item.completed);
  const todos = records.filter(item => item.kind === 'todo' && !item.completed);
  const memos = records.filter(item => item.kind === 'memo');
  const open = (id: string) => { setSelected(id); setConfirmDelete(false); setDeleteError(''); };

  useEffect(() => {
    if (saving || pending > 0) {
      hadDrafts.current = true;
      setJustSaved(false);
      return;
    }
    if (!hadDrafts.current || unsaved > 0) return;
    hadDrafts.current = false;
    setJustSaved(true);
    const timer = window.setTimeout(() => setJustSaved(false), 1800);
    return () => window.clearTimeout(timer);
  }, [saving, pending, unsaved]);

  function addTodo() {
    if (!todo.trim()) return;
    store.create('todo', todo);
    setTodo('');
    todoInput.current?.focus();
  }

  async function remove() {
    if (!record) return;
    setDeleting(true);
    setDeleteError('');
    try {
      await store.remove(record.id);
      open('');
    } catch (reason) {
      setDeleteError(reason instanceof Error ? reason.message : '删除未能完成，请重试。');
      await store.load();
    } finally {
      setDeleting(false);
    }
  }

  function todoRow(item: GameRecord) {
    const status = state.drafts[item.id];
    return <li className="record-todo" key={item.id} data-record-id={item.id}>
      <span className="todo-check-wrap">
        <input type="checkbox" aria-label={(item.completed ? '恢复待办：' : '完成待办：') + item.title} checked={item.completed} disabled={passive || status?.conflict}
          onChange={event => store.edit(item.id, { completed: event.target.checked })} />
        <span className="todo-check-visual" aria-hidden="true">
          <Check size={11} strokeWidth={2.75} />
        </span>
      </span>
      <button type="button" className="record-todo-title" disabled={passive} onClick={() => open(item.id)} title="编辑待办">
        <span>{item.title}</span>
        {status?.error ? <CircleAlert size={14} className="record-error-icon" aria-label="未保存" /> : status?.saving ? <LoaderCircle size={13} className="spin" aria-label="正在保存" /> : null}
      </button>
    </li>;
  }

  const showStatusPill = unsaved > 0 || saving || pending > 0 || justSaved;

  return <section className="records-panel" aria-label="游戏记录" data-entry-id={gameId}>
    {state.error && <div className="records-load-error" role="alert"><CircleAlert size={16} /><span>{state.error}</span>{!state.removed && <button type="button" className="text-button" onClick={() => { void store.load(); }}>重新加载</button>}</div>}
    {!state.loaded && !state.error ? <div className="dialog-empty" role="status"><LoaderCircle size={20} className="spin" /><p>正在加载记录…</p></div> : record ? <div className="record-editor" key={record.id}>
      <header className="record-editor-heading">
        <button type="button" className="text-button" onClick={() => open('')}><ArrowLeft size={15} />返回记录</button>
        <span>{record.kind === 'todo' ? '待办事项' : '备忘录'}</span>
      </header>
      <fieldset disabled={passive || deleting}>
        {record.kind === 'memo' && <input className="record-title-input" aria-label="备忘录标题" placeholder="标题（可选）" value={record.title} autoFocus
          onChange={event => store.edit(record.id, { title: event.target.value }, !(event.nativeEvent as InputEvent).isComposing)}
          onCompositionEnd={() => { void store.save(record.id); }} />}
        <textarea className="record-body-input" aria-label={record.kind === 'todo' ? '待办内容' : '备忘录正文'}
          placeholder={record.kind === 'todo' ? '写下待办内容…' : '记下进度、线索或下次继续的位置…'}
          value={record.kind === 'todo' ? record.title : record.body} autoFocus={record.kind === 'todo'}
          onChange={event => store.edit(record.id, record.kind === 'todo' ? { title: event.target.value } : { body: event.target.value }, !(event.nativeEvent as InputEvent).isComposing)}
          onCompositionEnd={() => { void store.save(record.id); }} />
        {record.kind === 'todo' && <label className="record-completed-control"><input type="checkbox" checked={record.completed} onChange={event => store.edit(record.id, { completed: event.target.checked })} />标记为已完成</label>}
      </fieldset>
      {draft?.error && <div className="record-save-error" role="alert">
        <p><CircleAlert size={15} />{draft.error}</p>
        {draft.conflict ? <div>
          <button type="button" className="secondary-button" disabled={passive || !!state.error} onClick={() => { store.discard(record.id); }}>{state.records.some(item => item.id === record.id) ? '使用最新内容' : '丢弃草稿'}</button>
          <button type="button" className="secondary-button" disabled={passive || !!state.error} onClick={() => open(store.replaceWithDraft(record.id))}>{state.records.some(item => item.id === record.id) ? '用草稿替换' : '另存为新记录'}</button>
        </div> : <button type="button" className="text-button" disabled={passive} onClick={() => { void store.save(record.id); }}>重试保存</button>}
      </div>}
      {confirmDelete ? <section className="record-delete-confirm" aria-label="确认删除记录" onKeyDown={event => { if (event.key === 'Escape' && !deleting) { event.preventDefault(); event.stopPropagation(); setConfirmDelete(false); deleteButton.current?.focus(); } }}>
        <p>删除这条{record.kind === 'todo' ? '待办' : '备忘录'}？删除后无法恢复。</p>
        {deleteError && <p className="dialog-error" role="alert">{deleteError}</p>}
        <div>
          <button type="button" className="secondary-button" autoFocus disabled={deleting} onClick={() => { setConfirmDelete(false); deleteButton.current?.focus(); }}>取消</button>
          <button type="button" className="danger-button" disabled={deleting || passive} onClick={() => { void remove(); }}>{deleting ? <LoaderCircle size={14} className="spin" /> : <Trash2 size={14} />}确认删除</button>
        </div>
      </section> : <footer className="record-editor-footer">
        <span className="record-save-state" role="status">
          {draft?.saving ? <><LoaderCircle size={13} className="spin" />正在保存</> : draft ? !record.title.trim() && !record.body.trim() && !record.revision ? '输入即自动保存' : '尚未保存' : <><Check size={13} />已保存</>}
        </span>
        <button type="button" ref={deleteButton} className="text-button record-delete" disabled={passive || !!draft?.saving} onClick={() => { setConfirmDelete(true); setDeleteError(''); }}>
          <Trash2 size={14} />删除{record.kind === 'todo' ? '待办' : '备忘录'}
        </button>
      </footer>}
    </div> : state.loaded ? <div className="records-overview">
      <section className="records-group" aria-label="待办事项">
        <header>
          <h2><ListTodo size={15} />待办事项<span>{todos.length}</span></h2>
          {showStatusPill && <div className={'records-status' + (justSaved && !unsaved && !saving && !pending ? ' is-synced' : '')} role="status">
            {unsaved ? <><CircleAlert size={13} />{unsaved} 条未保存</> : saving ? <><LoaderCircle size={13} className="spin" />正在保存</> : pending ? <><FileText size={13} />{pending} 条待保存</> : <><Check size={13} />已保存</>}
          </div>}
        </header>
        {!passive && <form className="record-add-todo" onSubmit={event => { event.preventDefault(); addTodo(); }}>
          <input ref={todoInput} aria-label="新待办内容" placeholder="添加待办，回车即存…" value={todo} onChange={event => setTodo(event.target.value)}
            onKeyDown={event => { if (event.key === 'Enter' && (event.nativeEvent.isComposing || event.keyCode === 229)) event.preventDefault(); }} />
          <button type="submit" className="icon-button" aria-label="添加待办" title="添加待办" disabled={!todo.trim()}><Plus size={16} /></button>
        </form>}
        {todos.length ? <ul className="record-todos">{todos.map(todoRow)}</ul> : <p className="record-empty">{completed.length ? '待办已全部完成' : '暂无待办事项'}</p>}
        {!!completed.length && <details className="records-completed">
          <summary><ChevronDown size={13} />已完成<span>{completed.length}</span></summary>
          <ul className="record-todos">{completed.map(todoRow)}</ul>
        </details>}
      </section>

      <section className="records-group" aria-label="备忘录">
        <header>
          <h2><FileText size={15} />备忘录<span>{memos.length}</span></h2>
          {memos.length > 0 && <button type="button" className="text-button" disabled={passive} onClick={() => open(store.create('memo'))}><Plus size={14} />新建</button>}
        </header>
        {memos.length ? <ul className="record-memos">
          {memos.map(item => <li key={item.id}>
            <button type="button" disabled={passive} onClick={() => open(item.id)} data-record-id={item.id}>
              <span className="record-memo-title">
                <span>{recordTitle(item)}</span>
                {state.drafts[item.id]?.error && <CircleAlert size={13} className="record-error-icon" aria-label="未保存" />}
              </span>
              <span className="record-memo-preview">{item.body ? item.body.replace(/\s+/g, ' ').slice(0, 120) : '点击开始记录…'}</span>
            </button>
          </li>)}
        </ul> : passive ? <p className="record-empty">暂无备忘录</p> : <button type="button" className="record-memos-empty record-memos-empty-btn" onClick={() => open(store.create('memo'))}>
          <Plus size={15} />
          <span>新建备忘录</span>
        </button>}
      </section>
    </div> : null}
  </section>;
}
