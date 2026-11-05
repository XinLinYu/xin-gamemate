export interface HostInfo {
  version: string;
  cefVersion: string;
  trayAvailable: boolean;
  windowVisible: boolean;
  maximized: boolean;
}

export interface GameEntry {
  id: string;
  name: string;
  source: 'steam' | 'manual';
  cover: string;
  imported: boolean;
  pinned: boolean;
  compatibility: 'unverified' | 'verified' | 'unsupported';
}

export interface GameDetails extends GameEntry {
  launchEntry: string;
  compatibilityReason: string;
  compatibilityConditions: string;
}
export interface SteamStatus { entries: GameEntry[]; issues: string[]; }

export interface PlaySession {
  id: string;
  status: 'unconfirmed' | 'running' | 'exited';
  processes: number;
  generation: number;
  firstReveal: boolean;
  page: 'records' | 'search' | 'ai';
}

export interface GameRecord {
  id: string;
  kind: 'todo' | 'memo';
  title: string;
  body: string;
  completed: boolean;
  revision: number;
}

export class HostError extends Error {
  code: number;
  constructor(code: number, message: string) { super(message); this.code = code; }
}

export interface SessionStatus {
  entries: PlaySession[];
  currentId: string;
  error: string;
  canCorrect: boolean;
  associationToken?: string;
}

export interface AssociationCandidate {
  name: string;
  executable: string;
  launcher: boolean;
  platformClient: boolean;
  suggestions: string[];
}

export interface Preferences {
  view: 'grid' | 'list';
  closeAction: 'ask' | 'hide' | 'quit';
}

export interface ShortcutPreferences {
  toggleShortcut: string;
  modeShortcut: string;
  toggleAvailable: boolean;
  modeAvailable: boolean;
  toggleError: string;
  modeError: string;
}

type HostMethod = 'app.info' | 'window.hide' | 'window.show' | 'app.quit' |
  'window.minimize' | 'window.toggleMaximize' | 'window.close' | 'window.resolveClose' |
  'window.opacity' | 'window.layout' |
  'library.list' | 'library.scanSteam' | 'library.pickManual' | 'library.import' |
  'library.pickSteam' | 'library.steamStatus' | 'library.refreshSteam' | 'library.pin' | 'library.rename' | 'library.directory' |
  'library.open' | 'library.remove' | 'library.get' | 'settings.get' | 'settings.set' |
  'browser.open' | 'browser.bounds' | 'browser.action' | 'browser.status' | 'overlay.status' | 'overlay.mode' |
  'data.read' | 'data.write' | 'credentials.status' | 'credentials.save' | 'credentials.remove' |
  'records.list' | 'records.save' | 'records.remove' |
  'session.status' | 'session.current' | 'session.page' | 'session.correct' |
  'session.candidate' | 'session.bind' | 'session.cancel';

export interface OverlayStatus extends ShortcutPreferences {
  entryId: string;
  phase: 'idle' | 'attaching' | 'waiting' | 'attached' | 'failed';
  error: string;
  failureStage: string;
  failureCode: number;
  presentCalls: number;
  queueSource: number;
  queuePending: boolean;
  vulkanError: string;
  hotkeys: boolean;
  interactive: boolean;
  collapsed: boolean;
  visible: boolean;
  opacity: number;
  settingsError: string;
  api: number;
  presents: number;
}

declare global {
  interface Window {
    gamemateQuery?: (query: {
      request: string;
      persistent: boolean;
      onSuccess: (response: string) => void;
      onFailure: (code: number, message: string) => void;
    }) => number;
    gamemateQueryCancel?: (id: number) => void;
  }
}

export function callHost<T = void>(method: HostMethod, params?: Record<string, unknown>): Promise<T> {
  return new Promise((resolve, reject) => {
    const query = window.gamemateQuery;
    if (!query) {
      reject(new Error('尚未连接桌面程序。请从 Xin GameMate 桌面入口打开。'));
      return;
    }
    let id = 0;
    const timer = method === 'library.pickManual' || method === 'library.pickSteam' || method === 'library.open' ? undefined : window.setTimeout(() => {
      window.gamemateQueryCancel?.(id);
      reject(new Error('桌面程序暂未响应，请重新连接。'));
    }, method === 'library.scanSteam' ? 60000 : 10000);
    id = query({
      request: JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }),
      persistent: false,
      onSuccess(response) {
        window.clearTimeout(timer);
        try {
          resolve(JSON.parse(response) as T);
        } catch {
          reject(new Error('桌面程序返回了无法识别的结果，请重新连接。'));
        }
      },
      onFailure(code, message) {
        window.clearTimeout(timer);
        reject(new HostError(code, message));
      },
    });
  });
}
