import { useEffect, useSyncExternalStore } from 'react';
import { callHost } from './host';

export type MainThemeMode = 'dark' | 'light' | 'system';
export type CompanionThemeMode = 'dark' | 'light' | 'follow';
export type ResolvedTheme = 'dark' | 'light';

export interface UiPreferences {
  mainTheme: MainThemeMode;
  companionTheme: CompanionThemeMode;
  onboardingDone: boolean;
}

const STORAGE_KEY = 'xgm.ui.preferences.v1';

const DEFAULTS: UiPreferences = {
  mainTheme: 'dark',
  companionTheme: 'dark',
  onboardingDone: false,
};

function readPreferences(): UiPreferences {
  try {
    const raw = window.localStorage.getItem(STORAGE_KEY);
    if (!raw) return DEFAULTS;
    const parsed = JSON.parse(raw) as Partial<UiPreferences>;
    return {
      mainTheme: parsed.mainTheme === 'light' || parsed.mainTheme === 'system' ? parsed.mainTheme : 'dark',
      companionTheme: parsed.companionTheme === 'light' || parsed.companionTheme === 'follow' ? parsed.companionTheme : 'dark',
      onboardingDone: parsed.onboardingDone === true,
    };
  } catch {
    return DEFAULTS;
  }
}

let current: UiPreferences = readPreferences();
const listeners = new Set<() => void>();

function notify() {
  listeners.forEach(listener => listener());
}

function writePreferences(next: UiPreferences) {
  current = next;
  try {
    window.localStorage.setItem(STORAGE_KEY, JSON.stringify(next));
  } catch {
    // Keep in-memory state when storage is restricted.
  }
  notify();
}

export function updateUiPreferences(patch: Partial<UiPreferences>) {
  writePreferences({ ...current, ...patch });
}

export function getUiPreferences(): UiPreferences {
  return current;
}

function subscribe(listener: () => void) {
  listeners.add(listener);
  return () => { listeners.delete(listener); };
}

window.addEventListener('storage', event => {
  if (event.key !== STORAGE_KEY && event.key !== null) return;
  current = readPreferences();
  notify();
});

const systemLightQuery = typeof window !== 'undefined' && window.matchMedia
  ? window.matchMedia('(prefers-color-scheme: light)')
  : null;

let systemTheme: ResolvedTheme = systemLightQuery?.matches ? 'light' : 'dark';
const systemListeners = new Set<() => void>();
systemLightQuery?.addEventListener('change', event => {
  systemTheme = event.matches ? 'light' : 'dark';
  systemListeners.forEach(listener => listener());
});

function subscribeSystem(listener: () => void) {
  systemListeners.add(listener);
  return () => { systemListeners.delete(listener); };
}

export function resolveTheme(prefs: UiPreferences, isCompanion: boolean, system: ResolvedTheme): ResolvedTheme {
  const mainResolved: ResolvedTheme = prefs.mainTheme === 'system' ? system : prefs.mainTheme;
  if (!isCompanion) return mainResolved;
  return prefs.companionTheme === 'follow' ? mainResolved : prefs.companionTheme;
}

export function useUiPreferences() {
  return useSyncExternalStore(subscribe, getUiPreferences, () => DEFAULTS);
}

const syncedNativeThemes: Partial<Record<'main' | 'companion', ResolvedTheme>> = {};

export function useResolvedTheme(isCompanion: boolean): ResolvedTheme {
  const prefs = useUiPreferences();
  const sys = useSyncExternalStore(subscribeSystem, () => systemTheme, () => 'dark' as ResolvedTheme);
  const resolved = resolveTheme(prefs, isCompanion, sys);
  useEffect(() => {
    document.documentElement.dataset.theme = resolved;
    const meta = document.querySelector<HTMLMetaElement>('meta[name="color-scheme"]');
    if (meta) meta.content = resolved;
    const slot = isCompanion ? 'companion' : 'main';
    if (!window.gamemateQuery || syncedNativeThemes[slot] === resolved) return;
    syncedNativeThemes[slot] = resolved;
    const key = isCompanion ? 'companionThemeResolved' : 'mainThemeResolved';
    void callHost('settings.set', { key, value: resolved }).catch(() => {
      delete syncedNativeThemes[slot];
    });
  }, [resolved, isCompanion]);
  return resolved;
}
