export interface HostInfo {
  version: string;
  cefVersion: string;
  trayAvailable: boolean;
  windowVisible: boolean;
  maximized: boolean;
  elevated?: boolean;
}

export interface RelaunchElevatedResponse {
  relaunching: boolean;
  alreadyElevated: boolean;
  cancelled: boolean;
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

export type SessionAccessStatus = 'ok' | 'privilege_mismatch' | 'protected_process';

export interface PlaySession {
  id: string;
  status: 'unconfirmed' | 'running' | 'exited';
  accessStatus?: SessionAccessStatus;
  accessError?: number;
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
  steamElevated?: boolean;
  hostElevated?: boolean;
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

export type ModelProviderId = 'deepseek' | 'glm' | 'qwen' | 'doubao';
export type ModelVerifyStatus = 'unverified' | 'verified' | 'no_web_search' | 'failed';

export interface ProviderRegionSpec {
  id: string;
  label: string;
  baseUrl: string;
}

export interface ProviderModelPreset {
  id: string;
  label: string;
  contextWindow: number;
  outputReserve: number;
  note: string;
}

export interface ProviderSpec {
  id: ModelProviderId;
  label: string;
  defaultBaseUrl: string;
  regions: ProviderRegionSpec[];
  recommendedModels: ProviderModelPreset[];
  modelPlaceholder: string;
  baseUrlHint: string;
  webSearchNote: string;
}

export interface ModelConfig {
  id: string;
  name: string;
  provider: ModelProviderId;
  model: string;
  baseUrl: string;
  contextWindow: number;
  outputReserve: number;
  verifyStatus: ModelVerifyStatus;
  verifyMessage: string;
  verifiedAt: string;
  hasCredential: boolean;
  isDefault: boolean;
  customBaseUrl: boolean;
}

export interface ModelsListResponse {
  defaultId: string;
  items: ModelConfig[];
}

export interface ModelSaveResponse extends ModelsListResponse {
  saved: ModelConfig;
}

export interface ModelTestResponse {
  item: ModelConfig | null;
  status: ModelVerifyStatus;
  message: string;
  sourceCount: number;
  stale: boolean;
}

export interface AiSourceCitation {
  title: string;
  url: string;
}

export interface AiAttachment {
  id: string;
  url: string;
  width: number;
  height: number;
  bytes: number;
}

export interface AiDraftAttachment {
  draftId: string;
  url: string;
  width: number;
  height: number;
  bytes: number;
  source?: string;
}

export interface AiConversation {
  id: string;
  gameId: string;
  title: string;
  modelConfigId: string;
  hasSummary: boolean;
  summaryThroughTurnId: string;
  createdAt: string;
  updatedAt: string;
  turnCount: number;
  generating: boolean;
}

export type AiTurnStatus = 'streaming' | 'completed' | 'failed' | 'interrupted';
export type AiTurnStage = '' | 'preparing' | 'summarizing' | 'searching' | 'answering';

export interface AiTurn {
  id: string;
  conversationId: string;
  gameId: string;
  question: string;
  answer: string;
  reasoning: string;
  sources: AiSourceCitation[];
  attachments: AiAttachment[];
  skippedHistoryImages: boolean;
  status: AiTurnStatus;
  stage: AiTurnStage;
  errorCode: string;
  errorMessage: string;
  provider: string;
  model: string;
  modelName: string;
  createdAt: string;
  updatedAt: string;
}

export interface AiSendResponse {
  conversation: AiConversation;
  turn: AiTurn;
}

export type UpdatePhase = 'idle' | 'checking' | 'up_to_date' | 'downloading' | 'ready' | 'installing' | 'error';

export interface UpdateStatus {
  status: UpdatePhase;
  currentVersion: string;
  latestVersion: string;
  releaseName: string;
  releaseNotes: string;
  publishedAt: string;
  releaseUrl: string;
  installerName: string;
  sha256: string;
  downloadedBytes: number;
  totalBytes: number;
  progressPercent: number;
  installedBuild: boolean;
  manual: boolean;
  checkedAt: string;
  error: string;
}

export interface UpdateInstallResponse {
  launched: boolean;
  dryRun: boolean;
  installerName: string;
}

type HostMethod = 'app.info' | 'app.openLicenses' | 'app.openLogs' | 'app.relaunchElevated' | 'window.hide' | 'window.show' | 'app.quit' |
  'window.minimize' | 'window.toggleMaximize' | 'window.close' | 'window.resolveClose' |
  'window.opacity' | 'window.layout' |
  'library.list' | 'library.scanSteam' | 'library.pickManual' | 'library.import' |
  'library.pickSteam' | 'library.steamStatus' | 'library.refreshSteam' | 'library.pin' | 'library.rename' | 'library.directory' |
  'library.open' | 'library.remove' | 'library.get' | 'settings.get' | 'settings.set' |
  'browser.open' | 'browser.bounds' | 'browser.action' | 'browser.status' | 'overlay.status' | 'overlay.mode' |
  'data.read' | 'data.write' | 'credentials.status' | 'credentials.save' | 'credentials.remove' |
  'models.providers' | 'models.list' | 'models.save' | 'models.remove' | 'models.setDefault' | 'models.test' |
  'ai.conversations' | 'ai.turns' | 'ai.create' | 'ai.rename' | 'ai.selectModel' | 'ai.send' |
  'ai.retry' | 'ai.stop' | 'ai.deleteConversation' | 'ai.openSource' |
  'ai.captureScreen' | 'ai.stageImage' | 'ai.cropDraft' | 'ai.discardDraft' | 'ai.restoreTurnAttachments' |
  'records.list' | 'records.save' | 'records.remove' |
  'session.status' | 'session.current' | 'session.page' | 'session.correct' |
  'session.candidate' | 'session.bind' | 'session.cancel' |
  'update.status' | 'update.check' | 'update.install';

export interface OverlayStatus extends ShortcutPreferences {
  entryId: string;
  phase: 'idle' | 'attaching' | 'waiting' | 'attached' | 'failed';
  error: string;
  failureStage: string;
  failureCode: number;
  targetArch?: string;
  vulkanRestartRequired?: boolean;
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
      reject(new Error('请在 Xin GameMate 应用内打开此页面。'));
      return;
    }
    let id = 0;
    const timer = method === 'library.pickManual' || method === 'library.pickSteam' || method === 'library.open' || method === 'app.relaunchElevated' ? undefined : window.setTimeout(() => {
      window.gamemateQueryCancel?.(id);
      reject(new Error('响应超时，请稍后重试。'));
    }, method === 'library.scanSteam' ? 60000 : method === 'models.test' ? 45000 :
      (method === 'ai.captureScreen' || method === 'ai.stageImage' || method === 'ai.cropDraft') ? 15000 : 10000);
    id = query({
      request: JSON.stringify({ version: 1, method, ...(params ? { params } : {}) }),
      persistent: false,
      onSuccess(response) {
        window.clearTimeout(timer);
        try {
          resolve(JSON.parse(response) as T);
        } catch {
          reject(new Error('数据加载异常，请点击重试。'));
        }
      },
      onFailure(code, message) {
        window.clearTimeout(timer);
        reject(new HostError(code, message));
      },
    });
  });
}
