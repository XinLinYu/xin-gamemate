import { useEffect, useState } from 'react';
import type { GameEntry } from './host';

export interface MonogramPalette {
  id: number;
  rgb: string;
  secondaryRgb: string;
  label: string;
}

export interface AmbientPalette {
  primary: string;
  secondary: string;
}

// 6 curated dual-tone jewel palettes for coverless games & ambient light fallbacks.
export const JEWEL_PALETTES: readonly MonogramPalette[] = [
  { id: 0, rgb: '34, 136, 255', secondaryRgb: '0, 208, 255', label: 'sapphire' },
  { id: 1, rgb: '214, 132, 52', secondaryRgb: '48, 102, 168', label: 'amber' },
  { id: 2, rgb: '38, 178, 134', secondaryRgb: '24, 138, 208', label: 'emerald' },
  { id: 3, rgb: '138, 92, 224', secondaryRgb: '212, 74, 132', label: 'amethyst' },
  { id: 4, rgb: '204, 78, 96', secondaryRgb: '78, 72, 174', label: 'crimson' },
  { id: 5, rgb: '20, 174, 218', secondaryRgb: '52, 114, 232', label: 'cyan' },
];

export const DEFAULT_AMBIENT_RGB = '34, 136, 255';
export const DEFAULT_AMBIENT_PALETTE: AmbientPalette = {
  primary: '34, 136, 255',
  secondary: '0, 208, 255',
};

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

const sampleCache = new Map<string, AmbientPalette>();
const inflight = new Map<string, Promise<AmbientPalette | null>>();

function clampChannel(value: number): number {
  return Math.round(Math.min(232, Math.max(46, value)));
}

function sampleImagePalette(url: string): Promise<AmbientPalette | null> {
  const cached = sampleCache.get(url);
  if (cached) return Promise.resolve(cached);
  const existing = inflight.get(url);
  if (existing) return existing;

  const task = new Promise<AmbientPalette | null>(resolve => {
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
        const pixels: { r: number; g: number; b: number; w: number }[] = [];

        for (let i = 0; i < data.length; i += 4) {
          const r = data[i];
          const g = data[i + 1];
          const b = data[i + 2];
          if (data[i + 3] < 180) continue;
          const max = Math.max(r, g, b);
          const min = Math.min(r, g, b);
          const lum = (max + min) / 2;
          if (lum < 22 || lum > 238) continue;
          const sat = max === 0 ? 0 : (max - min) / max;
          const w = 0.25 + sat * sat * 2.2;
          rSum += r * w;
          gSum += g * w;
          bSum += b * w;
          weightSum += w;
          pixels.push({ r, g, b, w });
        }

        if (weightSum <= 0) { resolve(null); return; }
        const pr = clampChannel(rSum / weightSum);
        const pg = clampChannel(gSum / weightSum);
        const pb = clampChannel(bSum / weightSum);

        // Extract secondary chromatic accent weighted by Euclidean distance from primary.
        let srSum = 0;
        let sgSum = 0;
        let sbSum = 0;
        let sWeight = 0;
        for (const px of pixels) {
          const dist = Math.hypot(px.r - pr, px.g - pg, px.b - pb);
          if (dist < 44) continue;
          const sw = px.w * (dist / 120);
          srSum += px.r * sw;
          sgSum += px.g * sw;
          sbSum += px.b * sw;
          sWeight += sw;
        }

        const secondary = sWeight > 0
          ? `${clampChannel(srSum / sWeight)}, ${clampChannel(sgSum / sWeight)}, ${clampChannel(sbSum / sWeight)}`
          : `${clampChannel(pb * 0.72 + 24)}, ${clampChannel(pg * 0.85 + 22)}, ${clampChannel(pr * 0.65 + 78)}`;

        const palette: AmbientPalette = { primary: `${pr}, ${pg}, ${pb}`, secondary };
        sampleCache.set(url, palette);
        resolve(palette);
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

export function useAmbientPalette(game: GameEntry | null | undefined): AmbientPalette {
  const tone = game ? JEWEL_PALETTES[monogramTone(game.name)] : null;
  const fallback: AmbientPalette = tone
    ? { primary: tone.rgb, secondary: tone.secondaryRgb }
    : DEFAULT_AMBIENT_PALETTE;
  const cover = game?.cover ?? '';
  const [palette, setPalette] = useState<AmbientPalette>(() => (cover && sampleCache.get(cover)) || fallback);

  useEffect(() => {
    if (!cover) {
      setPalette(fallback);
      return;
    }
    const cached = sampleCache.get(cover);
    if (cached) {
      setPalette(cached);
      return;
    }
    setPalette(fallback);
    let alive = true;
    void sampleImagePalette(cover).then(sampled => {
      if (alive && sampled) setPalette(sampled);
    });
    return () => { alive = false; };
  }, [cover, fallback.primary, fallback.secondary]);

  return palette;
}

export function useAmbientRgb(game: GameEntry | null | undefined): string {
  return useAmbientPalette(game).primary;
}
