// Copyright (c) Meta Platforms, Inc. and affiliates.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// Pure browser ES module implementing the MSPIX01/MSPIX02 pixel avatar pack
// contracts documented in protocols/PIXEL_AVATAR.md.

export const MAX_PACK_BYTES = 65536;
export const CAPABILITIES = 15;
export const ACTION_IDS = Object.freeze({
  idle: 0,
  listening: 1,
  thinking: 2,
  working: 3,
  speaking: 4,
  happy: 5,
  tap: 6,
  boot: 7,
  error: 8,
  off: 9,
});

const MAGIC_V1 = new Uint8Array([0x4d, 0x53, 0x50, 0x49, 0x58, 0x30, 0x31, 0x00]); // MSPIX01\0
const MAGIC_V2 = new Uint8Array([0x4d, 0x53, 0x50, 0x49, 0x58, 0x30, 0x32, 0x00]); // MSPIX02\0
const HEADER_SIZE = 64;
const ACTION_HEADER_SIZE = 8;
const FRAME_HEADER_SIZE = 12;
const MIN_EDGE = 16;
const MAX_EDGE = 128;
const MAX_ACTIONS = 10;
const MAX_ACTION_FRAMES = 30;
const MAX_TOTAL_FRAMES = 120;
const MIN_FRAME_MS = 20;
const MAX_FRAME_MS = 5000;
const MAX_ACTION_MS = 30000;
const VALID_ACTION_IDS = new Set(Object.values(ACTION_IDS));
const ACTION_ID_TO_NAME = Object.freeze(
  Object.fromEntries(Object.entries(ACTION_IDS).map(([name, id]) => [id, name])),
);
const HEX_KEY_RE = /^[0-9a-fA-F]{64}$/;

// Precomputed IEEE CRC32 lookup table (reflected polynomial 0xEDB88320).
const CRC32_TABLE = new Uint32Array(256);
for (let i = 0; i < 256; i++) {
  let c = i;
  for (let bit = 0; bit < 8; bit++) {
    c = (c & 1) !== 0 ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
  }
  CRC32_TABLE[i] = c >>> 0;
}

/**
 * Compute unsigned IEEE CRC32 matching Python zlib.crc32(bytes) & 0xffffffff.
 * @param {Uint8Array} bytes
 * @returns {number}
 */
export function crc32(bytes) {
  let crc = 0xffffffff;
  for (let i = 0; i < bytes.length; i++) {
    crc = CRC32_TABLE[(crc ^ bytes[i]) & 0xff] ^ (crc >>> 8);
  }
  return (crc ^ 0xffffffff) >>> 0;
}

function clampByte(value) {
  const n = Math.trunc(value);
  if (n < 0) return 0;
  if (n > 255) return 255;
  return n;
}

/**
 * Convert RGB888 to little-endian numeric RGB565 matching avatar_pixel.compiler._rgb565.
 * @param {number} r
 * @param {number} g
 * @param {number} b
 * @returns {number}
 */
export function rgb888To565(r, g, b) {
  const cr = clampByte(r);
  const cg = clampByte(g);
  const cb = clampByte(b);
  return ((cr >> 3) << 11) | ((cg >> 2) << 5) | (cb >> 3);
}

function rgb565To888(color) {
  const r = (color >> 11) & 31;
  const g = (color >> 5) & 63;
  const b = color & 31;
  return [(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)];
}

function roundRatio(numerator, denominator) {
  return Math.floor((numerator + Math.floor(denominator / 2)) / denominator);
}

function validateDimensions(width, height, rgba) {
  if (!Number.isInteger(width) || !Number.isInteger(height) || width < 1 || height < 1) {
    throw new Error("invalid_dimensions");
  }
  if (!rgba || rgba.length !== width * height * 4) {
    throw new Error("invalid_image");
  }
}

function resolveSourceKey(sourceKey) {
  if (sourceKey === null || sourceKey === undefined) {
    return new Uint8Array(32);
  }
  if (typeof sourceKey === "string") {
    if (!HEX_KEY_RE.test(sourceKey)) {
      throw new Error("invalid_source_key");
    }
    const bytes = new Uint8Array(32);
    for (let i = 0; i < 32; i++) {
      bytes[i] = Number.parseInt(sourceKey.slice(i * 2, i * 2 + 2), 16);
    }
    return bytes;
  }
  if (sourceKey instanceof Uint8Array && sourceKey.length === 32) {
    return new Uint8Array(sourceKey);
  }
  throw new Error("invalid_source_key");
}

function hasMagic(bytes, magic) {
  if (bytes.length < magic.length) return false;
  for (let i = 0; i < magic.length; i++) {
    if (bytes[i] !== magic[i]) return false;
  }
  return true;
}

/**
 * Conservative uniform-white background matting mirroring avatar_pixel/matte.py.
 * Returns a new Uint8ClampedArray; never mutates the input.
 * @param {Uint8Array | Uint8ClampedArray} rgba
 * @param {number} width
 * @param {number} height
 * @returns {Uint8ClampedArray}
 */
export function removeWhiteBackground(rgba, width, height) {
  validateDimensions(width, height, rgba);
  const total = width * height;
  const out = new Uint8ClampedArray(rgba);

  // Skip images that already carry transparency.
  for (let i = 0; i < total; i++) {
    if (out[i * 4 + 3] < 250) {
      return out;
    }
  }

  const minima = new Uint8Array(total);
  const borderWhite = new Uint8Array(total);
  const floodWhite = new Uint8Array(total);

  for (let i = 0; i < total; i++) {
    const o = i * 4;
    const r = out[o];
    const g = out[o + 1];
    const b = out[o + 2];
    const a = out[o + 3];
    const minC = Math.min(r, g, b);
    const maxC = Math.max(r, g, b);
    const spread = maxC - minC;
    minima[i] = minC;
    if (a >= 240 && minC >= 225 && spread <= 22) {
      borderWhite[i] = 1;
    }
    if (a >= 240 && minC >= 220 && spread <= 26) {
      floodWhite[i] = 1;
    }
  }

  // All four corners must be near-neutral white.
  const corners = [0, width - 1, (height - 1) * width, total - 1];
  for (const c of corners) {
    if (!borderWhite[c]) {
      return out;
    }
  }

  // Unique border cells, >= 98% must be near-neutral white.
  const borderSeen = new Uint8Array(total);
  const borderIndices = [];
  const addBorder = (idx) => {
    if (!borderSeen[idx]) {
      borderSeen[idx] = 1;
      borderIndices.push(idx);
    }
  };
  for (let x = 0; x < width; x++) {
    addBorder(x);
    addBorder((height - 1) * width + x);
  }
  for (let y = 0; y < height; y++) {
    addBorder(y * width);
    addBorder(y * width + width - 1);
  }

  let borderWhiteCount = 0;
  for (let i = 0; i < borderIndices.length; i++) {
    if (borderWhite[borderIndices[i]]) {
      borderWhiteCount++;
    }
  }
  if (borderWhiteCount * 100 < borderIndices.length * 98) {
    return out;
  }

  // 4-connected BFS flood fill starting from white border pixels.
  const retained = new Uint8Array(total);
  retained.fill(255);
  const queue = new Int32Array(total);
  let head = 0;
  let tail = 0;
  for (let i = 0; i < borderIndices.length; i++) {
    const idx = borderIndices[i];
    if (floodWhite[idx] && retained[idx]) {
      retained[idx] = 0;
      queue[tail++] = idx;
    }
  }

  while (head < tail) {
    const idx = queue[head++];
    const x = idx % width;
    const y = (idx - x) / width;
    if (x > 0 && retained[idx - 1] && floodWhite[idx - 1]) {
      retained[idx - 1] = 0;
      queue[tail++] = idx - 1;
    }
    if (x + 1 < width && retained[idx + 1] && floodWhite[idx + 1]) {
      retained[idx + 1] = 0;
      queue[tail++] = idx + 1;
    }
    if (y > 0 && retained[idx - width] && floodWhite[idx - width]) {
      retained[idx - width] = 0;
      queue[tail++] = idx - width;
    }
    if (y + 1 < height && retained[idx + width] && floodWhite[idx + width]) {
      retained[idx + width] = 0;
      queue[tail++] = idx + width;
    }
  }

  // Never manufacture an empty-alpha pack.
  if (tail === total) {
    return out;
  }

  // Narrow 1-px soft-edge pass with white backdrop decontamination (mirroring matte.py).
  const alpha = new Uint8Array(retained);
  for (let i = 0; i < total; i++) {
    if (!retained[i]) continue;
    const o = i * 4;
    const r = out[o];
    const g = out[o + 1];
    const b = out[o + 2];
    const minC = minima[i];
    const maxC = Math.max(r, g, b);
    if (minC < 224 || maxC - minC > 32) continue;

    const x = i % width;
    const y = (i - x) / width;
    let touchesBg = false;
    let strength = 0;
    const inspectNeighbor = (n) => {
      if (retained[n] === 0) {
        touchesBg = true;
      } else if (minima[n] < 220) {
        const s = 255 - minima[n];
        if (s > strength) strength = s;
      }
    };
    if (x > 0) inspectNeighbor(i - 1);
    if (x + 1 < width) inspectNeighbor(i + 1);
    if (y > 0) inspectNeighbor(i - width);
    if (y + 1 < height) inspectNeighbor(i + width);
    if (!touchesBg || strength === 0) continue;

    const opacity = Math.max(1, Math.min(255, roundRatio((255 - minC) * 255, strength)));
    alpha[i] = opacity;
  }

  for (let i = 0; i < total; i++) {
    const o = i * 4;
    const a = alpha[i];
    if (a === 0) {
      out[o] = 0;
      out[o + 1] = 0;
      out[o + 2] = 0;
      out[o + 3] = 0;
    } else if (a < 255) {
      out[o] = Math.max(0, Math.min(255, roundRatio(Math.max(0, out[o] - (255 - a)) * 255, a)));
      out[o + 1] = Math.max(0, Math.min(255, roundRatio(Math.max(0, out[o + 1] - (255 - a)) * 255, a)));
      out[o + 2] = Math.max(0, Math.min(255, roundRatio(Math.max(0, out[o + 2] - (255 - a)) * 255, a)));
      out[o + 3] = a;
    }
  }
  return out;
}

function rgbDistSq(r1, g1, b1, r2, g2, b2) {
  const dr = r1 - r2;
  const dg = g1 - g2;
  const db = b1 - b2;
  return dr * dr + dg * dg + db * db;
}

function bucketStats(entries) {
  let rMin = 255;
  let rMax = 0;
  let gMin = 255;
  let gMax = 0;
  let bMin = 255;
  let bMax = 0;
  let weight = 0;
  let firstC = entries[0].c565;
  for (let i = 0; i < entries.length; i++) {
    const e = entries[i];
    if (e.r < rMin) rMin = e.r;
    if (e.r > rMax) rMax = e.r;
    if (e.g < gMin) gMin = e.g;
    if (e.g > gMax) gMax = e.g;
    if (e.b < bMin) bMin = e.b;
    if (e.b > bMax) bMax = e.b;
    if (e.c565 < firstC) firstC = e.c565;
    weight += e.count;
  }
  const rRange = rMax - rMin;
  const gRange = gMax - gMin;
  const bRange = bMax - bMin;
  const maxRange = Math.max(rRange, gRange, bRange);
  let channel = 1; // prefer green on ties (human perceptual sensitivity)
  if (rRange > gRange && rRange >= bRange) channel = 0;
  else if (bRange > gRange && bRange > rRange) channel = 2;
  return { entries, weight, maxRange, channel, firstC };
}

function medianCutPalette(histogram, maxColors) {
  const candidates = [...histogram.keys()].sort((a, b) => a - b);
  if (candidates.length <= maxColors) {
    return Uint16Array.from(candidates);
  }

  const allEntries = candidates.map((c565) => {
    const [r, g, b] = rgb565To888(c565);
    return { c565, r, g, b, count: histogram.get(c565) };
  });

  const buckets = [bucketStats(allEntries)];
  while (buckets.length < maxColors) {
    let bestIdx = -1;
    let bestRange = 0;
    let bestWeight = -1;
    let bestFirst = Infinity;
    for (let i = 0; i < buckets.length; i++) {
      const b = buckets[i];
      if (b.entries.length < 2 || b.maxRange === 0) continue;
      if (
        b.maxRange > bestRange ||
        (b.maxRange === bestRange && b.weight > bestWeight) ||
        (b.maxRange === bestRange && b.weight === bestWeight && b.firstC < bestFirst)
      ) {
        bestIdx = i;
        bestRange = b.maxRange;
        bestWeight = b.weight;
        bestFirst = b.firstC;
      }
    }
    if (bestIdx < 0) break;

    const chosen = buckets[bestIdx];
    const chKey = chosen.channel === 0 ? "r" : chosen.channel === 1 ? "g" : "b";
    const sorted = chosen.entries.slice().sort((a, b) => {
      if (a[chKey] !== b[chKey]) return a[chKey] - b[chKey];
      return a.c565 - b.c565;
    });

    const half = chosen.weight / 2;
    let acc = 0;
    let split = 1;
    for (let i = 0; i < sorted.length - 1; i++) {
      acc += sorted[i].count;
      split = i + 1;
      if (acc >= half) break;
    }

    buckets.splice(
      bestIdx,
      1,
      bucketStats(sorted.slice(0, split)),
      bucketStats(sorted.slice(split)),
    );
  }

  // Pick distinct representative RGB565 colors closest to each bucket's weighted mean.
  const selected = new Set();
  for (let i = 0; i < buckets.length; i++) {
    const entries = buckets[i].entries;
    let rSum = 0;
    let gSum = 0;
    let bSum = 0;
    let total = 0;
    for (let j = 0; j < entries.length; j++) {
      const e = entries[j];
      rSum += e.r * e.count;
      gSum += e.g * e.count;
      bSum += e.b * e.count;
      total += e.count;
    }
    const tr = Math.round(rSum / total);
    const tg = Math.round(gSum / total);
    const tb = Math.round(bSum / total);

    let bestColor = -1;
    let bestDist = Infinity;
    for (let j = 0; j < allEntries.length; j++) {
      const e = allEntries[j];
      if (selected.has(e.c565)) continue;
      const dist = rgbDistSq(e.r, e.g, e.b, tr, tg, tb);
      if (dist < bestDist || (dist === bestDist && e.c565 < bestColor)) {
        bestDist = dist;
        bestColor = e.c565;
      }
    }
    if (bestColor >= 0) {
      selected.add(bestColor);
    }
  }

  return Uint16Array.from([...selected].sort((a, b) => a - b));
}

/**
 * Quantize an RGBA frame into an indexed RGB565 palette with separate A8 alpha.
 * Uses exact palette preservation whenever unique visible RGB565 colors <= maxColors,
 * and deterministic Median-Cut quantization otherwise.
 * @param {Uint8Array | Uint8ClampedArray} rgba
 * @param {number} width
 * @param {number} height
 * @param {{ maxColors?: number, dither?: boolean }} [options]
 * @returns {{ palette: Uint16Array, indices: Uint8Array, alpha: Uint8Array }}
 */
export function quantizeFrame(rgba, width, height, { maxColors = 24, dither = false } = {}) {
  validateDimensions(width, height, rgba);
  if (!Number.isInteger(maxColors) || maxColors < 2 || maxColors > 64) {
    throw new Error("invalid_colors");
  }
  if (typeof dither !== "boolean") {
    throw new Error("invalid_dither");
  }

  const cells = width * height;
  const histogram = new Map();
  const alpha = new Uint8Array(cells);
  for (let i = 0; i < cells; i++) {
    const o = i * 4;
    const a = rgba[o + 3];
    alpha[i] = a;
    if (a > 0) {
      const c565 = rgb888To565(rgba[o], rgba[o + 1], rgba[o + 2]);
      histogram.set(c565, (histogram.get(c565) ?? 0) + 1);
    }
  }
  if (histogram.size === 0) {
    throw new Error("blank_image");
  }

  const palette = medianCutPalette(histogram, maxColors);
  const pLen = palette.length;
  const pr = new Uint8Array(pLen);
  const pg = new Uint8Array(pLen);
  const pb = new Uint8Array(pLen);
  const exact = new Map();
  for (let i = 0; i < pLen; i++) {
    const [r, g, b] = rgb565To888(palette[i]);
    pr[i] = r;
    pg[i] = g;
    pb[i] = b;
    exact.set(palette[i], i);
  }

  // Skip dithering when every visible RGB565 color already fits exactly.
  let useDither = dither;
  if (useDither) {
    let allFit = true;
    for (const c565 of histogram.keys()) {
      if (!exact.has(c565)) {
        allFit = false;
        break;
      }
    }
    if (allFit) useDither = false;
  }

  const indices = new Uint8Array(cells);
  if (!useDither) {
    const cache = new Map();
    for (let i = 0; i < cells; i++) {
      if (alpha[i] === 0) continue;
      const o = i * 4;
      const c565 = rgb888To565(rgba[o], rgba[o + 1], rgba[o + 2]);
      let idx = cache.get(c565);
      if (idx === undefined) {
        if (exact.has(c565)) {
          idx = exact.get(c565);
        } else {
          const [tr, tg, tb] = rgb565To888(c565);
          let bestDist = Infinity;
          idx = 0;
          for (let p = 0; p < pLen; p++) {
            const d = rgbDistSq(tr, tg, tb, pr[p], pg[p], pb[p]);
            if (d < bestDist) {
              bestDist = d;
              idx = p;
            }
          }
        }
        cache.set(c565, idx);
      }
      indices[i] = idx;
    }
    return { palette, indices, alpha };
  }

  // Fixed-point Floyd-Steinberg matching avatar_pixel.compiler._indices.
  const stride = width + 2;
  let rowR = new Int32Array(stride);
  let rowG = new Int32Array(stride);
  let rowB = new Int32Array(stride);
  for (let y = 0; y < height; y++) {
    const nextR = new Int32Array(stride);
    const nextG = new Int32Array(stride);
    const nextB = new Int32Array(stride);
    for (let x = 0; x < width; x++) {
      const i = y * width + x;
      if (alpha[i] === 0) continue;
      const o = i * 4;
      const rr = clampByte(rgba[o] + Math.floor(rowR[x + 1] / 16));
      const rg = clampByte(rgba[o + 1] + Math.floor(rowG[x + 1] / 16));
      const rb = clampByte(rgba[o + 2] + Math.floor(rowB[x + 1] / 16));

      let bestIdx = 0;
      let bestDist = Infinity;
      for (let p = 0; p < pLen; p++) {
        const d = rgbDistSq(rr, rg, rb, pr[p], pg[p], pb[p]);
        if (d < bestDist) {
          bestDist = d;
          bestIdx = p;
        }
      }
      indices[i] = bestIdx;

      const er = rr - pr[bestIdx];
      const eg = rg - pg[bestIdx];
      const eb = rb - pb[bestIdx];
      rowR[x + 2] += er * 7;
      rowG[x + 2] += eg * 7;
      rowB[x + 2] += eb * 7;
      nextR[x] += er * 3;
      nextG[x] += eg * 3;
      nextB[x] += eb * 3;
      nextR[x + 1] += er * 5;
      nextG[x + 1] += eg * 5;
      nextB[x + 1] += eb * 5;
      nextR[x + 2] += er;
      nextG[x + 2] += eg;
      nextB[x + 2] += eb;
    }
    rowR = nextR;
    rowG = nextG;
    rowB = nextB;
  }
  return { palette, indices, alpha };
}

function buildFramePayload(palette, indices, alpha) {
  const paletteBytes = palette.length * 2;
  const payload = new Uint8Array(paletteBytes + indices.length + alpha.length);
  const view = new DataView(payload.buffer);
  for (let i = 0; i < palette.length; i++) {
    view.setUint16(i * 2, palette[i], true);
  }
  payload.set(indices, paletteBytes);
  payload.set(alpha, paletteBytes + indices.length);
  return payload;
}

function writeHeader(pack, magic, width, height, count, keyBytes, payloadCrc) {
  pack.set(magic, 0);
  const view = new DataView(pack.buffer, pack.byteOffset, pack.byteLength);
  view.setUint32(8, pack.length, true);
  view.setUint16(12, width, true);
  view.setUint16(14, height, true);
  view.setUint16(16, count, true);
  view.setUint16(18, 0, true);
  view.setUint32(20, CAPABILITIES, true);
  pack.set(keyBytes, 24);
  view.setUint32(56, payloadCrc, true);
  view.setUint32(60, crc32(pack.subarray(0, 60)), true);
}

/**
 * Encode a single static RGBA image into an MSPIX01 binary pack.
 * @param {{
 *   width: number,
 *   height: number,
 *   rgba: Uint8Array | Uint8ClampedArray,
 *   maxColors?: number,
 *   dither?: boolean,
 *   removeWhite?: boolean,
 *   sourceKey?: string | Uint8Array | null,
 * }} options
 * @returns {Uint8Array}
 */
export function encodeMspix01({
  width,
  height,
  rgba,
  maxColors = 24,
  dither = false,
  removeWhite = false,
  sourceKey = null,
}) {
  if (
    !Number.isInteger(width) ||
    !Number.isInteger(height) ||
    width < MIN_EDGE ||
    width > MAX_EDGE ||
    height < MIN_EDGE ||
    height > MAX_EDGE
  ) {
    throw new Error("invalid_dimensions");
  }
  validateDimensions(width, height, rgba);
  const keyBytes = resolveSourceKey(sourceKey);
  const source = removeWhite ? removeWhiteBackground(rgba, width, height) : rgba;
  const { palette, indices, alpha } = quantizeFrame(source, width, height, { maxColors, dither });
  const payload = buildFramePayload(palette, indices, alpha);
  const total = HEADER_SIZE + payload.length;
  if (total > MAX_PACK_BYTES) {
    throw new Error("pack_bytes_exceeded");
  }
  const pack = new Uint8Array(total);
  pack.set(payload, HEADER_SIZE);
  writeHeader(pack, MAGIC_V1, width, height, palette.length, keyBytes, crc32(payload));
  return pack;
}

/**
 * Encode multi-action animated RGBA frames into an MSPIX02 binary pack.
 * @param {{
 *   width: number,
 *   height: number,
 *   actions: Array<{
 *     actionId: number,
 *     loop: boolean,
 *     frames: Array<{ rgba: Uint8Array | Uint8ClampedArray, durationMs: number }>,
 *   }>,
 *   maxColors?: number,
 *   dither?: boolean,
 *   sourceKey?: string | Uint8Array | null,
 * }} options
 * @returns {Uint8Array}
 */
export function encodeMspix02({
  width,
  height,
  actions,
  maxColors = 24,
  dither = false,
  sourceKey = null,
}) {
  if (
    !Number.isInteger(width) ||
    !Number.isInteger(height) ||
    width < MIN_EDGE ||
    width > MAX_EDGE ||
    height < MIN_EDGE ||
    height > MAX_EDGE
  ) {
    throw new Error("invalid_dimensions");
  }
  const keyBytes = resolveSourceKey(sourceKey);
  if (!Array.isArray(actions) || actions.length < 1 || actions.length > MAX_ACTIONS) {
    throw new Error("invalid_actions");
  }

  const seenIds = new Set();
  for (const action of actions) {
    if (
      !action ||
      !Number.isInteger(action.actionId) ||
      !VALID_ACTION_IDS.has(action.actionId) ||
      seenIds.has(action.actionId)
    ) {
      throw new Error("invalid_action");
    }
    if (typeof action.loop !== "boolean") {
      throw new Error("invalid_action_loop");
    }
    if (action.actionId === ACTION_IDS.idle && !action.loop) {
      throw new Error("idle_must_loop");
    }
    if (
      !Array.isArray(action.frames) ||
      action.frames.length < 1 ||
      action.frames.length > MAX_ACTION_FRAMES
    ) {
      throw new Error("invalid_action_frames");
    }
    seenIds.add(action.actionId);
  }
  if (!seenIds.has(ACTION_IDS.idle)) {
    throw new Error("idle_action_required");
  }

  const sortedActions = actions.slice().sort((a, b) => a.actionId - b.actionId);
  const encodedActions = [];
  let payloadSize = 0;
  let totalFrames = 0;

  for (const action of sortedActions) {
    let durationTotal = 0;
    const encodedFrames = [];
    payloadSize += ACTION_HEADER_SIZE;
    for (const frame of action.frames) {
      if (totalFrames >= MAX_TOTAL_FRAMES) {
        throw new Error("animation_frame_count_exceeded");
      }
      if (
        !frame ||
        !Number.isInteger(frame.durationMs) ||
        frame.durationMs < MIN_FRAME_MS ||
        frame.durationMs > MAX_FRAME_MS
      ) {
        throw new Error("invalid_frame_duration");
      }
      validateDimensions(width, height, frame.rgba);
      durationTotal += frame.durationMs;
      if (durationTotal > MAX_ACTION_MS) {
        throw new Error("action_duration_exceeded");
      }
      const { palette, indices, alpha } = quantizeFrame(frame.rgba, width, height, {
        maxColors,
        dither,
      });
      const framePayload = buildFramePayload(palette, indices, alpha);
      payloadSize += FRAME_HEADER_SIZE + framePayload.length;
      if (HEADER_SIZE + payloadSize > MAX_PACK_BYTES) {
        throw new Error("pack_bytes_exceeded");
      }
      encodedFrames.push({
        durationMs: frame.durationMs,
        paletteCount: palette.length,
        payload: framePayload,
        crc: crc32(framePayload),
      });
      totalFrames++;
    }
    encodedActions.push({
      actionId: action.actionId,
      flags: action.loop ? 1 : 0,
      frames: encodedFrames,
    });
  }

  const total = HEADER_SIZE + payloadSize;
  const pack = new Uint8Array(total);
  const view = new DataView(pack.buffer);
  let offset = HEADER_SIZE;
  for (const action of encodedActions) {
    view.setUint16(offset, action.actionId, true);
    view.setUint16(offset + 2, action.flags, true);
    view.setUint16(offset + 4, action.frames.length, true);
    view.setUint16(offset + 6, 0, true);
    offset += ACTION_HEADER_SIZE;
    for (const frame of action.frames) {
      view.setUint16(offset, frame.durationMs, true);
      view.setUint16(offset + 2, frame.paletteCount, true);
      view.setUint32(offset + 4, frame.payload.length, true);
      view.setUint32(offset + 8, frame.crc, true);
      offset += FRAME_HEADER_SIZE;
      pack.set(frame.payload, offset);
      offset += frame.payload.length;
    }
  }

  const payloadCrc = crc32(pack.subarray(HEADER_SIZE));
  writeHeader(pack, MAGIC_V2, width, height, encodedActions.length, keyBytes, payloadCrc);
  return pack;
}

/**
 * Return a copy of an MSPIX01/MSPIX02 pack with source_key (offset 24..56) and
 * header_crc (offset 60..64) updated for a paired device's 64-hex-char pairing key.
 * @param {Uint8Array} pack
 * @param {string} pairingKeyHex
 * @returns {Uint8Array}
 */
export function bindPack(pack, pairingKeyHex) {
  if (!(pack instanceof Uint8Array) || pack.length < HEADER_SIZE) {
    throw new Error("invalid_pack_size");
  }
  if (!hasMagic(pack, MAGIC_V1) && !hasMagic(pack, MAGIC_V2)) {
    throw new Error("invalid_pack_header");
  }
  if (typeof pairingKeyHex !== "string" || !HEX_KEY_RE.test(pairingKeyHex)) {
    throw new Error("invalid_source_key");
  }
  const out = new Uint8Array(pack);
  const keyBytes = resolveSourceKey(pairingKeyHex);
  out.set(keyBytes, 24);
  const view = new DataView(out.buffer);
  view.setUint32(60, crc32(out.subarray(0, 60)), true);
  return out;
}

function decodeFramePayload(payload, width, height, paletteCount) {
  if (!Number.isInteger(paletteCount) || paletteCount < 1 || paletteCount > 64) {
    throw new Error("invalid_palette_count");
  }
  const pixelCount = width * height;
  const expectedSize = paletteCount * 2 + pixelCount * 2;
  if (payload.length !== expectedSize) {
    throw new Error("invalid_frame_payload_size");
  }
  const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
  const paletteRgb = new Array(paletteCount);
  for (let i = 0; i < paletteCount; i++) {
    paletteRgb[i] = rgb565To888(view.getUint16(i * 2, true));
  }
  const indexOffset = paletteCount * 2;
  const alphaOffset = indexOffset + pixelCount;
  const rgba = new Uint8ClampedArray(pixelCount * 4);
  let hasOpaque = false;
  for (let i = 0; i < pixelCount; i++) {
    const idx = payload[indexOffset + i];
    if (idx >= paletteCount) {
      throw new Error("invalid_palette_index");
    }
    const alpha = payload[alphaOffset + i];
    if (alpha > 0) {
      hasOpaque = true;
      const [r, g, b] = paletteRgb[idx];
      const o = i * 4;
      rgba[o] = r;
      rgba[o + 1] = g;
      rgba[o + 2] = b;
      rgba[o + 3] = alpha;
    }
  }
  if (!hasOpaque) {
    throw new Error("blank_image");
  }
  return rgba;
}

/**
 * Decode and strictly validate an MSPIX01 or MSPIX02 binary pack into RGBA frames.
 * @param {Uint8Array} pack
 * @returns {{
 *   format: "MSPIX01" | "MSPIX02",
 *   width: number,
 *   height: number,
 *   byteLength: number,
 *   sourceKeyHex: string,
 *   actions: Array<{
 *     actionId: number,
 *     name: string,
 *     loop: boolean,
 *     frames: Array<{ durationMs: number, rgba: Uint8ClampedArray }>,
 *   }>,
 * }}
 */
export function decodeMspix(pack) {
  if (!(pack instanceof Uint8Array) || pack.length < HEADER_SIZE || pack.length > MAX_PACK_BYTES) {
    throw new Error("invalid_pack_size");
  }
  const isV1 = hasMagic(pack, MAGIC_V1);
  const isV2 = hasMagic(pack, MAGIC_V2);
  if (!isV1 && !isV2) {
    throw new Error("invalid_pack_header");
  }
  const view = new DataView(pack.buffer, pack.byteOffset, pack.byteLength);
  const totalSize = view.getUint32(8, true);
  if (totalSize !== pack.length) {
    throw new Error("invalid_pack_size");
  }
  const width = view.getUint16(12, true);
  const height = view.getUint16(14, true);
  if (width < MIN_EDGE || width > MAX_EDGE || height < MIN_EDGE || height > MAX_EDGE) {
    throw new Error("invalid_dimensions");
  }
  const count = view.getUint16(16, true);
  const flags = view.getUint16(18, true);
  const capabilities = view.getUint32(20, true);
  if (flags !== 0 || capabilities !== CAPABILITIES) {
    throw new Error("invalid_pack_header");
  }
  const payloadCrc = view.getUint32(56, true);
  const headerCrc = view.getUint32(60, true);
  if (headerCrc !== crc32(pack.subarray(0, 60)) || payloadCrc !== crc32(pack.subarray(HEADER_SIZE))) {
    throw new Error("invalid_pack_crc");
  }
  let sourceKeyHex = "";
  for (let i = 24; i < 56; i++) {
    sourceKeyHex += pack[i].toString(16).padStart(2, "0");
  }

  if (isV1) {
    const rgba = decodeFramePayload(pack.subarray(HEADER_SIZE), width, height, count);
    return {
      format: "MSPIX01",
      width,
      height,
      byteLength: pack.length,
      sourceKeyHex,
      actions: [
        {
          actionId: ACTION_IDS.idle,
          name: "idle",
          loop: true,
          frames: [{ durationMs: 1000, rgba }],
        },
      ],
    };
  }

  if (count < 1 || count > MAX_ACTIONS) {
    throw new Error("invalid_actions");
  }
  const actions = [];
  const seenIds = new Set();
  let offset = HEADER_SIZE;
  let totalFrames = 0;

  for (let a = 0; a < count; a++) {
    if (offset + ACTION_HEADER_SIZE > pack.length) {
      throw new Error("invalid_pack_size");
    }
    const actionId = view.getUint16(offset, true);
    const aFlags = view.getUint16(offset + 2, true);
    const frameCount = view.getUint16(offset + 4, true);
    const reserved = view.getUint16(offset + 6, true);
    offset += ACTION_HEADER_SIZE;

    if (!VALID_ACTION_IDS.has(actionId) || seenIds.has(actionId)) {
      throw new Error("invalid_action");
    }
    if ((aFlags !== 0 && aFlags !== 1) || reserved !== 0) {
      throw new Error("invalid_action_loop");
    }
    const loop = aFlags === 1;
    if (actionId === ACTION_IDS.idle && !loop) {
      throw new Error("idle_must_loop");
    }
    if (frameCount < 1 || frameCount > MAX_ACTION_FRAMES) {
      throw new Error("invalid_action_frames");
    }
    seenIds.add(actionId);

    const frames = [];
    let durationTotal = 0;
    for (let f = 0; f < frameCount; f++) {
      if (totalFrames >= MAX_TOTAL_FRAMES) {
        throw new Error("animation_frame_count_exceeded");
      }
      if (offset + FRAME_HEADER_SIZE > pack.length) {
        throw new Error("invalid_pack_size");
      }
      const durationMs = view.getUint16(offset, true);
      const paletteCount = view.getUint16(offset + 2, true);
      const payloadSize = view.getUint32(offset + 4, true);
      const frameCrc = view.getUint32(offset + 8, true);
      offset += FRAME_HEADER_SIZE;

      if (durationMs < MIN_FRAME_MS || durationMs > MAX_FRAME_MS) {
        throw new Error("invalid_frame_duration");
      }
      durationTotal += durationMs;
      if (durationTotal > MAX_ACTION_MS) {
        throw new Error("action_duration_exceeded");
      }
      if (offset + payloadSize > pack.length) {
        throw new Error("invalid_pack_size");
      }
      const framePayload = pack.subarray(offset, offset + payloadSize);
      offset += payloadSize;
      if (crc32(framePayload) !== frameCrc) {
        throw new Error("invalid_frame_crc");
      }
      const rgba = decodeFramePayload(framePayload, width, height, paletteCount);
      frames.push({ durationMs, rgba });
      totalFrames++;
    }

    actions.push({
      actionId,
      name: ACTION_ID_TO_NAME[actionId],
      loop,
      frames,
    });
  }

  if (offset !== pack.length) {
    throw new Error("invalid_pack_size");
  }
  if (!seenIds.has(ACTION_IDS.idle)) {
    throw new Error("idle_action_required");
  }

  return {
    format: "MSPIX02",
    width,
    height,
    byteLength: pack.length,
    sourceKeyHex,
    actions,
  };
}
