// Copyright (c) 2026 Hey-Muse Workshop contributors.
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

// Pure ES module for Muse Avatar Studio: AI prompt generation, smart 3x2 sheet
// auto-slicing, high-res white matting with optional enclosed-hole cleanup,
// box downsampling, and 6-action MSPIX02 compilation. Zero DOM dependencies.

import { ACTION_IDS, decodeMspix, encodeMspix02 } from "./avatar-pack.js";

export const GEMINI_URL = "https://gemini.google.com/app";
export const CHATGPT_BASE_URL = "https://chatgpt.com/";
export const SHEET_ACTIONS = Object.freeze([
  "idle",
  "listening",
  "thinking",
  "speaking",
  "happy",
  "tap",
]);
export const DEFAULT_SUBJECT = "cute chibi Shiba Inu mascot";
export const STYLE_PRESETS = Object.freeze({
  sticker:
    "cute chibi sticker illustration (big head, expressive eyes, simple readable silhouette), clean closed bold dark outline around the entire character, vibrant flat cel-shaded colors, minimal tiny details so it stays super crisp when shrunk to 64x64 pixels.",
  pixel:
    "crisp 32-bit retro pixel art sprite, chunky visible pixel edges, clean closed dark pixel outline, limited vivid color palette, no anti-aliasing blur, super readable at 64x64 pixels.",
  clay:
    "cute minimalist 3D clay toy figurine, smooth matte vinyl look, clear dark rim contrast against pure white background, simple bold shapes, no floor shadow, stays readable at 64x64 pixels.",
});

const ONE_SHOT_ACTIONS = new Set(["happy", "tap", "boot"]);
const MAGIC_PREFIX = [0x4d, 0x53, 0x50, 0x49, 0x58, 0x30]; // "MSPIX0"

/**
 * Build the default 3x2 6-pose AI image prompt (Template A).
 * @param {{ subject?: string, style?: string }} [options]
 * @returns {string}
 */
export function buildAvatarPrompt({ subject = "", style = "sticker" } = {}) {
  const cleanSubject = String(subject ?? "").trim() || DEFAULT_SUBJECT;
  const styleDesc = Object.hasOwn(STYLE_PRESETS, style) ? STYLE_PRESETS[style] : STYLE_PRESETS.sticker;
  return [
    "Generate an image:",
    `Subject: ${cleanSubject}`,
    "",
    "Create a clean 3x2 character expression sheet (3 columns, 2 rows, landscape 3:2 aspect ratio) of the exact same chibi mascot character for a small round smartwatch screen.",
    "",
    "Strict layout & technical rules:",
    "- Pure solid flat white background (#FFFFFF) everywhere, NO gray backdrop, NO gradients, NO floor shadows, NO drop shadows, NO grid lines, NO borders, NO frames, NO text, NO numbers, NO labels.",
    "- Place 6 poses evenly in an invisible 3x2 grid with generous pure white padding around every pose so none of the characters touch each other or the image edges.",
    "- Keep the exact same character design, proportions, outfit, and colors in all 6 poses, centered at the same scale.",
    `- Visual style: ${styleDesc}`,
    "",
    "The 6 poses (left to right, top to bottom):",
    "1. Top-left (Idle): relaxed happy smile, facing forward, calm standing or sitting pose.",
    "2. Top-center (Listening): eyes wide open and attentive, slight cute head tilt, ear perked or hand near ear listening carefully.",
    "3. Top-right (Thinking): hand on chin looking slightly upward in curiosity, one tiny simple yellow lightbulb or question icon floating close beside the head.",
    "4. Bottom-left (Speaking): mouth open cheerfully talking, one small paw/hand raised in a friendly chatting gesture.",
    "5. Bottom-center (Happy): joyful squinted smiling eyes, rosy cheeks, both hands raised excitedly with two tiny simple sparkles close to the head.",
    "6. Bottom-right (Tapped): cute surprised blush reaction, little joyful hop with eyes shining.",
  ].join("\n");
}

/**
 * Replace only the Subject line inside an editable prompt while preserving custom edits.
 * @param {string} promptText
 * @param {string} subject
 * @returns {string}
 */
export function syncSubjectInPrompt(promptText, subject) {
  const cleanSubject = String(subject ?? "").trim() || DEFAULT_SUBJECT;
  const text = String(promptText ?? "");
  if (!text.trim()) return buildAvatarPrompt({ subject: cleanSubject });
  if (/^Subject:\s*.*$/m.test(text)) {
    return text.replace(/^Subject:\s*.*$/m, `Subject: ${cleanSubject}`);
  }
  if (/^Generate an image:\s*$/m.test(text)) {
    return text.replace(/^Generate an image:\s*$/m, `Generate an image:\nSubject: ${cleanSubject}`);
  }
  return `Generate an image:\nSubject: ${cleanSubject}\n\n${text}`;
}

/**
 * Replace only the Visual style line inside an editable prompt while preserving custom edits.
 * @param {string} promptText
 * @param {string} style
 * @returns {string}
 */
export function syncStyleInPrompt(promptText, style) {
  const styleDesc = Object.hasOwn(STYLE_PRESETS, style) ? STYLE_PRESETS[style] : STYLE_PRESETS.sticker;
  const text = String(promptText ?? "");
  if (!text.trim()) return buildAvatarPrompt({ style });
  if (/^- Visual style:\s*.*$/m.test(text)) {
    return text.replace(/^- Visual style:\s*.*$/m, `- Visual style: ${styleDesc}`);
  }
  return `${text}\n- Visual style: ${styleDesc}`;
}

/**
 * Build a ChatGPT pre-filled URL using its native ?q= query parameter.
 * @param {string} promptText
 * @returns {string}
 */
export function buildChatGptUrl(promptText) {
  const clean = String(promptText ?? "").trim();
  return `${CHATGPT_BASE_URL}?q=${encodeURIComponent(clean)}`;
}

/**
 * Detect whether a byte buffer starts with MSPIX01\0 or MSPIX02\0 magic bytes.
 * @param {Uint8Array} bytes
 * @returns {boolean}
 */
export function isMspixBytes(bytes) {
  if (!(bytes instanceof Uint8Array) || bytes.length < 8) return false;
  for (let i = 0; i < MAGIC_PREFIX.length; i++) {
    if (bytes[i] !== MAGIC_PREFIX[i]) return false;
  }
  return (bytes[6] === 0x31 || bytes[6] === 0x32) && bytes[7] === 0x00;
}

function isNearWhite(r, g, b, minThreshold = 225, maxSpread = 26) {
  const minC = r < g ? (r < b ? r : b) : g < b ? g : b;
  const maxC = r > g ? (r > b ? r : b) : g > b ? g : b;
  return minC >= minThreshold && maxC - minC <= maxSpread;
}

function isForegroundPixel(rgba, offset) {
  const a = rgba[offset + 3];
  if (a < 16) return false;
  return !isNearWhite(rgba[offset], rgba[offset + 1], rgba[offset + 2], 230, 22);
}

function findBestGutter(counts, lo, hi) {
  let minVal = Infinity;
  for (let i = lo; i < hi; i++) {
    if (counts[i] < minVal) minVal = counts[i];
  }
  let bestLen = -1;
  let bestMid = Math.floor((lo + hi) / 2);
  let curStart = -1;
  for (let i = lo; i < hi; i++) {
    if (counts[i] <= minVal) {
      if (curStart < 0) curStart = i;
    } else if (curStart >= 0) {
      const len = i - curStart;
      if (len > bestLen) {
        bestLen = len;
        bestMid = curStart + Math.floor(len / 2);
      }
      curStart = -1;
    }
  }
  if (curStart >= 0) {
    const len = hi - curStart;
    if (len > bestLen) {
      bestMid = curStart + Math.floor(len / 2);
    }
  }
  return bestMid;
}

/**
 * Smart white-gutter 3x2 sheet slicer (compatible with both 1:1 and 3:2 AI sheets).
 * Splits horizontal gutter first, then finds two vertical gutters per row independently.
 * @param {Uint8Array | Uint8ClampedArray} rgba
 * @param {number} width
 * @param {number} height
 * @returns {{
 *   ySplit: number,
 *   maxSide: number,
 *   cells: Array<{ action: string, rgba: Uint8ClampedArray, width: number, height: number, bbox: [number, number, number, number] }>,
 * }}
 */
export function sliceSpriteSheet3x2(rgba, width, height) {
  if (!Number.isInteger(width) || !Number.isInteger(height) || width < 48 || height < 32) {
    throw new Error("invalid_dimensions");
  }
  if (!rgba || rgba.length !== width * height * 4) {
    throw new Error("invalid_image");
  }

  const rowCounts = new Int32Array(height);
  for (let y = 0; y < height; y++) {
    let c = 0;
    const rowOff = y * width * 4;
    for (let x = 0; x < width; x++) {
      if (isForegroundPixel(rgba, rowOff + x * 4)) c++;
    }
    rowCounts[y] = c;
  }

  const ySplit = findBestGutter(rowCounts, Math.floor(height * 0.35), Math.ceil(height * 0.65));
  const rowBands = [
    [0, ySplit],
    [ySplit, height],
  ];
  const cells = [];
  let maxSide = 0;

  for (let rIdx = 0; rIdx < 2; rIdx++) {
    const [y0, y1] = rowBands[rIdx];
    const colCounts = new Int32Array(width);
    for (let x = 0; x < width; x++) {
      let c = 0;
      for (let y = y0; y < y1; y++) {
        if (isForegroundPixel(rgba, (y * width + x) * 4)) c++;
      }
      colCounts[x] = c;
    }

    const xSplit1 = findBestGutter(colCounts, Math.floor(width * 0.22), Math.ceil(width * 0.45));
    const xSplit2 = findBestGutter(colCounts, Math.floor(width * 0.55), Math.ceil(width * 0.78));
    const colBands = [
      [0, xSplit1],
      [xSplit1, xSplit2],
      [xSplit2, width],
    ];

    for (let cIdx = 0; cIdx < 3; cIdx++) {
      const [x0, x1] = colBands[cIdx];
      let minX = x1;
      let minY = y1;
      let maxX = x0 - 1;
      let maxY = y0 - 1;
      for (let y = y0; y < y1; y++) {
        const rowOff = y * width * 4;
        for (let x = x0; x < x1; x++) {
          if (isForegroundPixel(rgba, rowOff + x * 4)) {
            if (x < minX) minX = x;
            if (x > maxX) maxX = x;
            if (y < minY) minY = y;
            if (y > maxY) maxY = y;
          }
        }
      }
      if (maxX < minX || maxY < minY) {
        throw new Error("empty_sheet_cell");
      }
      const bx0 = Math.max(x0, minX - 4);
      const by0 = Math.max(y0, minY - 4);
      const bx1 = Math.min(x1, maxX + 5);
      const by1 = Math.min(y1, maxY + 5);
      const cw = bx1 - bx0;
      const ch = by1 - by0;
      const crop = new Uint8ClampedArray(cw * ch * 4);
      for (let y = 0; y < ch; y++) {
        const srcStart = ((by0 + y) * width + bx0) * 4;
        crop.set(rgba.subarray(srcStart, srcStart + cw * 4), y * cw * 4);
      }
      if (cw > maxSide) maxSide = cw;
      if (ch > maxSide) maxSide = ch;
      cells.push({
        action: SHEET_ACTIONS[rIdx * 3 + cIdx],
        rgba: crop,
        width: cw,
        height: ch,
        bbox: [bx0, by0, bx1, by1],
      });
    }
  }

  return { ySplit, maxSide, cells };
}

/**
 * High-resolution white-background flood-fill matte applied BEFORE downscaling
 * so narrow gaps stay open. Optionally removes enclosed background pockets
 * (e.g. body-to-tail gap) while keeping tiny eye highlights and large white fur intact.
 * @param {Uint8Array | Uint8ClampedArray} rgba
 * @param {number} width
 * @param {number} height
 * @param {{ removeEnclosedHoles?: boolean, minHoleRatio?: number, maxHoleFgRatio?: number }} [options]
 * @returns {Uint8ClampedArray}
 */
export function removeWhiteHighRes(
  rgba,
  width,
  height,
  { removeEnclosedHoles = false, minHoleRatio = 0.0012, maxHoleFgRatio = 0.18 } = {},
) {
  const total = width * height;
  const out = new Uint8ClampedArray(rgba);

  // Preserve images that already carry transparency.
  for (let i = 0; i < total; i++) {
    if (out[i * 4 + 3] < 250) return out;
  }

  // Require at least 80% of border pixels to be near-neutral white so opaque photos stay intact.
  let borderTotal = 0;
  let borderWhiteCount = 0;
  const checkBorder = (idx) => {
    borderTotal++;
    const o = idx * 4;
    if (isNearWhite(out[o], out[o + 1], out[o + 2], 225, 26)) borderWhiteCount++;
  };
  for (let x = 0; x < width; x++) {
    checkBorder(x);
    if (height > 1) checkBorder((height - 1) * width + x);
  }
  for (let y = 1; y < height - 1; y++) {
    checkBorder(y * width);
    if (width > 1) checkBorder(y * width + (width - 1));
  }
  if (borderTotal === 0 || borderWhiteCount * 100 < borderTotal * 80) {
    return out;
  }

  const visited = new Uint8Array(total);
  const queue = new Int32Array(total);
  let head = 0;
  let tail = 0;

  const seed = (idx) => {
    if (visited[idx]) return;
    const o = idx * 4;
    if (isNearWhite(out[o], out[o + 1], out[o + 2], 225, 26)) {
      visited[idx] = 1;
      queue[tail++] = idx;
    }
  };
  for (let x = 0; x < width; x++) {
    seed(x);
    seed((height - 1) * width + x);
  }
  for (let y = 1; y < height - 1; y++) {
    seed(y * width);
    seed(y * width + (width - 1));
  }

  while (head < tail) {
    const idx = queue[head++];
    const o = idx * 4;
    out[o] = 0;
    out[o + 1] = 0;
    out[o + 2] = 0;
    out[o + 3] = 0;
    const x = idx % width;
    const y = (idx - x) / width;
    if (x > 0) seed(idx - 1);
    if (x + 1 < width) seed(idx + 1);
    if (y > 0) seed(idx - width);
    if (y + 1 < height) seed(idx + width);
  }

  const exteriorCleared = tail;
  const fgCount = Math.max(1, total - exteriorCleared);

  if (removeEnclosedHoles) {
    const minHoleArea = Math.max(16, Math.round(total * minHoleRatio));
    const maxHoleArea = Math.max(minHoleArea, Math.round(fgCount * maxHoleFgRatio));
    const innerVisited = new Uint8Array(total);
    const compQueue = new Int32Array(total);

    for (let i = 0; i < total; i++) {
      if (visited[i] || innerVisited[i]) continue;
      const o = i * 4;
      if (!isNearWhite(out[o], out[o + 1], out[o + 2], 240, 16)) continue;

      let cHead = 0;
      let cTail = 0;
      innerVisited[i] = 1;
      compQueue[cTail++] = i;

      while (cHead < cTail) {
        const cur = compQueue[cHead++];
        const cx = cur % width;
        const cy = (cur - cx) / width;
        const tryPush = (nIdx) => {
          if (visited[nIdx] || innerVisited[nIdx]) return;
          const no = nIdx * 4;
          if (isNearWhite(out[no], out[no + 1], out[no + 2], 225, 26)) {
            innerVisited[nIdx] = 1;
            compQueue[cTail++] = nIdx;
          }
        };
        if (cx > 0) tryPush(cur - 1);
        if (cx + 1 < width) tryPush(cur + 1);
        if (cy > 0) tryPush(cur - width);
        if (cy + 1 < height) tryPush(cur + width);
      }

      if (cTail >= minHoleArea && cTail <= maxHoleArea) {
        for (let k = 0; k < cTail; k++) {
          const p = compQueue[k];
          const po = p * 4;
          out[po] = 0;
          out[po + 1] = 0;
          out[po + 2] = 0;
          out[po + 3] = 0;
          visited[p] = 1;
        }
      }
    }
  }

  // Soften 1-px whitish anti-aliased fringe adjacent to cleared background for crisp dark AMOLED edges.
  for (let y = 1; y < height - 1; y++) {
    const row = y * width;
    for (let x = 1; x < width - 1; x++) {
      const idx = row + x;
      if (visited[idx]) continue;
      if (!visited[idx - 1] && !visited[idx + 1] && !visited[idx - width] && !visited[idx + width]) {
        continue;
      }
      const o = idx * 4;
      const r = out[o];
      const g = out[o + 1];
      const b = out[o + 2];
      const minC = r < g ? (r < b ? r : b) : g < b ? g : b;
      const maxC = r > g ? (r > b ? r : b) : g > b ? g : b;
      if (minC >= 180 && maxC - minC <= 32) {
        out[o + 3] = Math.max(0, Math.min(255, (235 - minC) * 4));
      }
    }
  }

  return out;
}

/**
 * Premultiplied-alpha box resampling (downscale) / nearest-neighbor (upscale)
 * directly from a source sub-rectangle into a destination sub-rectangle.
 */
function blitResampled(src, srcW, srcH, sx0, sy0, sw, sh, dst, dstW, dstH, dx0, dy0, dw, dh) {
  if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
  const scaleX = sw / dw;
  const scaleY = sh / dh;

  for (let dy = 0; dy < dh; dy++) {
    const ty = dy0 + dy;
    if (ty < 0 || ty >= dstH) continue;
    const fy0 = sy0 + dy * scaleY;
    const fy1 = sy0 + (dy + 1) * scaleY;
    const iy0 = Math.max(0, Math.floor(fy0));
    const iy1 = Math.min(srcH, Math.max(iy0 + 1, Math.ceil(fy1)));

    for (let dx = 0; dx < dw; dx++) {
      const tx = dx0 + dx;
      if (tx < 0 || tx >= dstW) continue;
      const fx0 = sx0 + dx * scaleX;
      const fx1 = sx0 + (dx + 1) * scaleX;
      const ix0 = Math.max(0, Math.floor(fx0));
      const ix1 = Math.min(srcW, Math.max(ix0 + 1, Math.ceil(fx1)));

      let wSum = 0;
      let aSum = 0;
      let rSum = 0;
      let gSum = 0;
      let bSum = 0;

      for (let sy = iy0; sy < iy1; sy++) {
        const wy = Math.min(sy + 1, fy1) - Math.max(sy, fy0);
        const effWy = wy > 0 ? wy : 1;
        const rowOff = sy * srcW * 4;
        for (let sx = ix0; sx < ix1; sx++) {
          const wx = Math.min(sx + 1, fx1) - Math.max(sx, fx0);
          const w = effWy * (wx > 0 ? wx : 1);
          const o = rowOff + sx * 4;
          const a = src[o + 3];
          wSum += w;
          aSum += a * w;
          if (a > 0) {
            const wa = a * w;
            rSum += src[o] * wa;
            gSum += src[o + 1] * wa;
            bSum += src[o + 2] * wa;
          }
        }
      }

      const dstOff = (ty * dstW + tx) * 4;
      if (wSum <= 0 || aSum <= 0) {
        dst[dstOff] = 0;
        dst[dstOff + 1] = 0;
        dst[dstOff + 2] = 0;
        dst[dstOff + 3] = 0;
      } else {
        dst[dstOff] = Math.round(rSum / aSum);
        dst[dstOff + 1] = Math.round(gSum / aSum);
        dst[dstOff + 2] = Math.round(bSum / aSum);
        dst[dstOff + 3] = Math.min(255, Math.round(aSum / wSum));
      }
    }
  }
}

/**
 * Matte at high resolution (optional) and fit into a targetEdge x targetEdge RGBA square.
 * @param {{
 *   rgba: Uint8Array | Uint8ClampedArray,
 *   width: number,
 *   height: number,
 *   targetEdge: number,
 *   fit?: "contain" | "cover",
 *   alignBottom?: boolean,
 *   padRatio?: number,
 *   uniformMaxSide?: number,
 *   removeWhite?: boolean,
 *   removeEnclosedHoles?: boolean,
 * }} options
 * @returns {Uint8ClampedArray}
 */
export function prepareFrameRgba({
  rgba,
  width,
  height,
  targetEdge,
  fit = "contain",
  alignBottom = false,
  padRatio = 0.08,
  uniformMaxSide = 0,
  removeWhite = true,
  removeEnclosedHoles = false,
}) {
  const matted = removeWhite
    ? removeWhiteHighRes(rgba, width, height, { removeEnclosedHoles })
    : new Uint8ClampedArray(rgba);

  const out = new Uint8ClampedArray(targetEdge * targetEdge * 4);
  if (fit === "cover") {
    const side = Math.min(width, height);
    const sx0 = (width - side) / 2;
    const sy0 = (height - side) / 2;
    blitResampled(matted, width, height, sx0, sy0, side, side, out, targetEdge, targetEdge, 0, 0, targetEdge, targetEdge);
    return out;
  }

  const pad = Math.round(targetEdge * padRatio);
  const usable = Math.max(1, targetEdge - pad * 2);
  const refSide = uniformMaxSide > 0 ? Math.max(uniformMaxSide, width, height) : Math.max(width, height);
  const scale = usable / refSide;
  const dw = Math.max(1, Math.round(width * scale));
  const dh = Math.max(1, Math.round(height * scale));
  const dx0 = Math.floor((targetEdge - dw) / 2);
  const dy0 = alignBottom ? Math.max(0, targetEdge - pad - dh) : Math.floor((targetEdge - dh) / 2);

  blitResampled(matted, width, height, 0, 0, width, height, out, targetEdge, targetEdge, dx0, dy0, dw, dh);
  return out;
}

/**
 * Compile 1..6 populated DIY action slots into an MSPIX02 pack + decoded RGBA preview.
 * @param {{
 *   slots: Record<string, { rgba: Uint8Array | Uint8ClampedArray, width: number, height: number } | null>,
 *   edge?: number,
 *   maxColors?: number,
 *   dither?: boolean,
 *   removeWhite?: boolean,
 *   removeEnclosedHoles?: boolean,
 *   uniformMaxSide?: number,
 *   frameMs?: number,
 * }} options
 */
export function compileActionSlots({
  slots,
  edge = 64,
  maxColors = 48,
  dither = false,
  removeWhite = true,
  removeEnclosedHoles = false,
  uniformMaxSide = 0,
  frameMs = 250,
}) {
  if (!slots || !slots.idle) {
    throw new Error("idle_action_required");
  }
  const actions = [];
  for (const name of SHEET_ACTIONS) {
    const slot = slots[name];
    if (!slot) continue;
    const prepared = prepareFrameRgba({
      rgba: slot.rgba,
      width: slot.width,
      height: slot.height,
      targetEdge: edge,
      fit: "contain",
      alignBottom: uniformMaxSide > 0,
      padRatio: 0.08,
      uniformMaxSide,
      removeWhite,
      removeEnclosedHoles,
    });
    actions.push({
      actionId: ACTION_IDS[name],
      loop: !ONE_SHOT_ACTIONS.has(name),
      frames: [{ rgba: prepared, durationMs: frameMs }],
    });
  }

  const pack = encodeMspix02({
    width: edge,
    height: edge,
    actions,
    maxColors,
    dither,
  });
  const decoded = decodeMspix(pack);
  return { pack, decoded };
}
