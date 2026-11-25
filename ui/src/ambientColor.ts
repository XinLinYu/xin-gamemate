import { useEffect, useState } from 'react';
import type { GameEntry } from './host';

export interface MonogramPalette {
  id: number;
  rgb: string;
  label: string;
}

// 6 curated deep jewel tones for fallback covers & ambient glow fallback.
export const JEWEL_PALETTES: readonly MonogramPalette[] = [
  { id: 0, rgb: '42, 122, 232', label: 'sapphire' },
  { id: 1, rgb: '198, 134, 58', label: 'amber' },
  { id: 2, rgb: '38, 168, 128', label: 'emerald' },
  { id: 3, rgb: '132, 92, 214', label: 'amethyst' },
  { id: 4, rgb: '196, 78, 92', label: 'crimson' },
  { id: 5, rgb: '24, 166, 206', label: 'cyan' },
];

export const DEFAULT_AMBIENT_RGB = '34, 136, 255';

export function monogramTone(name: string): number {
  let hash = 0;
  for (const ch of name) hash = (hash * 31 + (ch.codePointAt(0) ?? 0)) >>> 0;
  return hash % JEWEL_PALETTES.length;
}

export function monogramInitial(name: string): string {
  const trimmed = name.trim();
  if (!trimmed) return 'G';
  const first = [...trimmed][0] ?? 'G';
  return first.toLocaleUpperCase();
}

const sampleCache = new Map<string, string>();
const inflight = new Map<string, Promise<string | null>>();

function sampleImageRgb(url: string): Promise<string | null> {
  if (sampleCache.has(url)) return Promise.resolve(sampleCache.get(url)!);
  const existing = inflight.get(url);
  if (existing) return existing;

  const task = new Promise<string | null>(resolve => {
    const img = new Image();
    img.decoding = 'async';
    img.onload = () => {
      try {
        const canvas = document.createElement('canvas');
        canvas.width = 16;
        canvas.height = 16;
        const ctx = canvas.getContext('2d', { willReadFrequently: true });
        if (!ctx) { resolve(null); return; }
        ctx.drawImage(img, 0, 0, 16, 16);
        const { data } = ctx.getImageData(0, 0, 16, 16);
        let rSum = 0;
        let gSum = 0;
        let bSum = 0;
        let weightSum = 0;
        for (let i = 0; i < data.length; i += 4) {
          const r = data[i];
          const g = data[i + 1];
          const b = data[i + 2];
          const a = data[i + 3];
          if (a < 180) continue;
          const max = Math.max(r, g, b);
          const min = Math.min(r, g, b);
          const lum = (max + min) / 2;
          // Prefer moderately luminous, chromatic pixels so ambient glow stays rich yet restrained.
          if (lum < 22 || lum > 238) continue;
          const sat = max === 0 ? 0 : (max - min) / max;
          const weight = 0.25 + sat * sat * 2.2;
          rSum += r * weight;
          gSum += g * weight;
          bSum += b * weight;
          weightSum += weight;
        }
        if (weightSum <= 0) { resolve(null); return; }
        const r = Math.round(Math.min(230, Math.max(48, rSum / weightSum)));
        const g = Math.round(Math.min(230, Math.max(48, gSum / weightSum)));
        const b = Math.round(Math.min(230, Math.max(48, bSum / weightSum)));
        const rgb = `${r}, ${g}, ${b}`;
        sampleCache.set(url, rgb);
        resolve(rgb);
      } catch {
        resolve(null);
      }
    };
    img.onerror = () => resolve(null);
    img.src = url;
  }).finally(() => { inflight.delete(url); });

  inflight.set(url, task);
  return task;
}

export function useAmbientRgb(game: GameEntry | null | undefined): string {
  const fallback = game ? JEWEL_PALETTES[monogramTone(game.name)].rgb : DEFAULT_AMBIENT_RGB;
  const cover = game?.cover ?? '';
  const [rgb, setRgb] = useState<string>(() => (cover && sampleCache.get(cover)) || fallback);

  useEffect(() => {
    if (!cover) {
      setRgb(fallback);
      return;
    }
    const cached = sampleCache.get(cover);
    if (cached) {
      setRgb(cached);
      return;
    }
    setRgb(fallback);
    let alive = true;
    void sampleImageRgb(cover).then(sampled => {
      if (alive && sampled) setRgb(sampled);
    });
    return () => { alive = false; };
  }, [cover, fallback]);

  return rgb;
}
