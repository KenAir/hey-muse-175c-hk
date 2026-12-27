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

// Procedural 48x48 pixel-art pet generator producing MSPIX02 packs under 65,536 bytes.

import { ACTION_IDS, encodeMspix02 } from "./avatar-pack.js";

export const PET_SIZE = 48;
export const PETS = Object.freeze(["cat", "panda", "shiba", "red_panda", "astronaut"]);
export const HATS = Object.freeze(["none", "bucket", "crown", "catears", "santa"]);
export const WEARS = Object.freeze(["none", "shades", "glasses", "bowtie", "scarf"]);
export const PALETTES = Object.freeze(["classic", "sakura", "mint", "cyber"]);
export const PREVIEW_ACTIONS = Object.freeze(["idle", "listening", "thinking", "speaking", "tap"]);

const COLOR_CACHE = new Map();

function parseColor(hex) {
  let c = COLOR_CACHE.get(hex);
  if (c) return c;
  const raw = hex.startsWith("#") ? hex.slice(1) : hex;
  const r = Number.parseInt(raw.slice(0, 2), 16);
  const g = Number.parseInt(raw.slice(2, 4), 16);
  const b = Number.parseInt(raw.slice(4, 6), 16);
  const a = raw.length === 8 ? Number.parseInt(raw.slice(6, 8), 16) : 255;
  c = [r, g, b, a];
  COLOR_CACHE.set(hex, c);
  return c;
}

class PixelCanvas {
  constructor(width, height) {
    this.width = width;
    this.height = height;
    this.rgba = new Uint8ClampedArray(width * height * 4);
  }

  isOpaque(x, y) {
    const ix = Math.round(x);
    const iy = Math.round(y);
    if (ix < 0 || ix >= this.width || iy < 0 || iy >= this.height) return false;
    return this.rgba[(iy * this.width + ix) * 4 + 3] > 0;
  }

  px(x, y, hex) {
    const ix = Math.round(x);
    const iy = Math.round(y);
    if (ix < 0 || ix >= this.width || iy < 0 || iy >= this.height) return;
    const [r, g, b, a] = parseColor(hex);
    const o = (iy * this.width + ix) * 4;
    this.rgba[o] = r;
    this.rgba[o + 1] = g;
    this.rgba[o + 2] = b;
    this.rgba[o + 3] = a;
  }

  hline(x0, x1, y, hex) {
    const start = Math.round(Math.min(x0, x1));
    const end = Math.round(Math.max(x0, x1));
    for (let x = start; x <= end; x++) {
      this.px(x, y, hex);
    }
  }

  vline(x, y0, y1, hex) {
    const start = Math.round(Math.min(y0, y1));
    const end = Math.round(Math.max(y0, y1));
    for (let y = start; y <= end; y++) {
      this.px(x, y, hex);
    }
  }

  rect(x, y, w, h, hex) {
    const ix = Math.round(x);
    const iy = Math.round(y);
    for (let dy = 0; dy < h; dy++) {
      for (let dx = 0; dx < w; dx++) {
        this.px(ix + dx, iy + dy, hex);
      }
    }
  }

  line(x0, y0, x1, y1, hex) {
    let ax = Math.round(x0);
    let ay = Math.round(y0);
    const bx = Math.round(x1);
    const by = Math.round(y1);
    const dx = Math.abs(bx - ax);
    const dy = Math.abs(by - ay);
    const sx = ax < bx ? 1 : -1;
    const sy = ay < by ? 1 : -1;
    let err = dx - dy;
    for (;;) {
      this.px(ax, ay, hex);
      if (ax === bx && ay === by) break;
      const e2 = 2 * err;
      if (e2 > -dy) {
        err -= dy;
        ax += sx;
      }
      if (e2 < dx) {
        err += dx;
        ay += sy;
      }
    }
  }

  ellipse(cx, cy, rx, ry, hex) {
    const x0 = Math.floor(cx - rx - 1);
    const x1 = Math.ceil(cx + rx + 1);
    const y0 = Math.floor(cy - ry - 1);
    const y1 = Math.ceil(cy + ry + 1);
    const invRx2 = 1 / (rx * rx);
    const invRy2 = 1 / (ry * ry);
    for (let y = y0; y <= y1; y++) {
      for (let x = x0; x <= x1; x++) {
        const dx = x - cx;
        const dy = y - cy;
        if (dx * dx * invRx2 + dy * dy * invRy2 <= 1.0) {
          this.px(x, y, hex);
        }
      }
    }
  }

  circle(cx, cy, r, hex) {
    this.ellipse(cx, cy, r, r, hex);
  }

  triangle(x0, y0, x1, y1, x2, y2, hex) {
    const minX = Math.floor(Math.min(x0, x1, x2));
    const maxX = Math.ceil(Math.max(x0, x1, x2));
    const minY = Math.floor(Math.min(y0, y1, y2));
    const maxY = Math.ceil(Math.max(y0, y1, y2));
    const area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    const sign = area >= 0 ? 1 : -1;
    for (let y = minY; y <= maxY; y++) {
      for (let x = minX; x <= maxX; x++) {
        const c1 = ((x1 - x0) * (y - y0) - (y1 - y0) * (x - x0)) * sign;
        const c2 = ((x2 - x1) * (y - y1) - (y2 - y1) * (x - x1)) * sign;
        const c3 = ((x0 - x2) * (y - y2) - (y0 - y2) * (x - x2)) * sign;
        if (c1 >= 0 && c2 >= 0 && c3 >= 0) {
          this.px(x, y, hex);
        }
      }
    }
  }

  outline(hex) {
    const toFill = [];
    for (let y = 0; y < this.height; y++) {
      for (let x = 0; x < this.width; x++) {
        if (this.isOpaque(x, y)) continue;
        if (
          this.isOpaque(x - 1, y) ||
          this.isOpaque(x + 1, y) ||
          this.isOpaque(x, y - 1) ||
          this.isOpaque(x, y + 1)
        ) {
          toFill.push([x, y]);
        }
      }
    }
    for (const [x, y] of toFill) {
      this.px(x, y, hex);
    }
  }
}

const THEMES = Object.freeze({
  classic: {
    outline: "#231d29",
    white: "#f6f2eb",
    cream: "#fff0d6",
    blush: "#ff99a8",
    pink: "#f57fa0",
    accent: "#d9434f",
    accentLight: "#ff6b72",
    accentDark: "#8f2431",
    hatMain: "#4d78a8",
    hatBand: "#f6d86b",
    wave: "#4cd8ff",
    heart: "#ff5c8a",
    sparkle: "#ffe066",
    thought: "#f4f8ff",
    gold: "#f5c43d",
    goldDark: "#b88218",
    metal: "#9ab0c7",
    visor: "#1c2a42",
    visorGlow: "#52e5ff",
  },
  sakura: {
    outline: "#3b2338",
    white: "#fff2f6",
    cream: "#ffe4ec",
    blush: "#ff85ad",
    pink: "#ff6ea0",
    accent: "#e35d90",
    accentLight: "#ff94bc",
    accentDark: "#9c325a",
    hatMain: "#f28db2",
    hatBand: "#fff0f6",
    wave: "#ff8cc6",
    heart: "#ff4f8b",
    sparkle: "#ffe399",
    thought: "#fff4f9",
    gold: "#ffd166",
    goldDark: "#c9922b",
    metal: "#d4b0c9",
    visor: "#2e1f3b",
    visorGlow: "#ff9bd0",
  },
  mint: {
    outline: "#19302e",
    white: "#f0fbf8",
    cream: "#dcf5ec",
    blush: "#ff9eb0",
    pink: "#f288a4",
    accent: "#28a88b",
    accentLight: "#5ed6b7",
    accentDark: "#186b59",
    hatMain: "#48b89f",
    hatBand: "#fff7d6",
    wave: "#58f0d0",
    heart: "#ff6b98",
    sparkle: "#ffe875",
    thought: "#effffa",
    gold: "#f5cb52",
    goldDark: "#b58b20",
    metal: "#8ec4be",
    visor: "#153238",
    visorGlow: "#66ffd9",
  },
  cyber: {
    outline: "#14162b",
    white: "#e6eeff",
    cream: "#cdd9ff",
    blush: "#ff5ec4",
    pink: "#ff4db8",
    accent: "#ff2ea6",
    accentLight: "#ff72cb",
    accentDark: "#941862",
    hatMain: "#2b305e",
    hatBand: "#00f0ff",
    wave: "#00f0ff",
    heart: "#ff38b8",
    sparkle: "#00f0ff",
    thought: "#d6faff",
    gold: "#ffd54a",
    goldDark: "#b58014",
    metal: "#7388c9",
    visor: "#0e1229",
    visorGlow: "#00f5ff",
  },
});

const ACTION_SPECS = Object.freeze([
  { name: "idle", actionId: ACTION_IDS.idle, loop: true, frames: [
    { durationMs: 650, dy: 0, pose: "idle0" },
    { durationMs: 650, dy: -1, pose: "idle1" },
    { durationMs: 160, dy: 0, pose: "blink" },
  ] },
  { name: "listening", actionId: ACTION_IDS.listening, loop: true, frames: [
    { durationMs: 300, dy: 0, pose: "listen0" },
    { durationMs: 300, dy: -1, pose: "listen1" },
  ] },
  { name: "thinking", actionId: ACTION_IDS.thinking, loop: true, frames: [
    { durationMs: 380, dy: 0, pose: "think0" },
    { durationMs: 380, dy: 0, pose: "think1" },
  ] },
  { name: "speaking", actionId: ACTION_IDS.speaking, loop: true, frames: [
    { durationMs: 180, dy: 0, pose: "speak0" },
    { durationMs: 180, dy: -1, pose: "speak1" },
    { durationMs: 180, dy: 0, pose: "speak2" },
  ] },
  { name: "tap", actionId: ACTION_IDS.tap, loop: false, frames: [
    { durationMs: 240, dy: -3, pose: "tap0" },
    { durationMs: 320, dy: -2, pose: "tap1" },
  ] },
]);

function drawEyes(c, pose, dy, eyeColor, highlight, y = 20, lx = 18, rx = 29, glowMode = false) {
  const ey = y + dy;
  if (pose === "blink") {
    c.hline(lx - 2, lx + 2, ey + 1, eyeColor);
    c.hline(rx - 2, rx + 2, ey + 1, eyeColor);
    return;
  }
  if (pose === "tap0" || pose === "tap1") {
    // Happy ^ ^ eyes
    for (const cx of [lx, rx]) {
      c.px(cx - 2, ey + 1, eyeColor);
      c.px(cx - 1, ey, eyeColor);
      c.px(cx, ey - 1, eyeColor);
      c.px(cx + 1, ey, eyeColor);
      c.px(cx + 2, ey + 1, eyeColor);
    }
    return;
  }
  if (glowMode) {
    const h = pose === "listen0" || pose === "listen1" ? 4 : 3;
    const shiftX = pose === "think0" || pose === "think1" ? 1 : 0;
    const shiftY = pose === "think0" || pose === "think1" ? -1 : 0;
    for (const cx of [lx, rx]) {
      c.rect(cx - 1 + shiftX, ey - 1 + shiftY, 3, h, eyeColor);
      c.px(cx - 1 + shiftX, ey - 1 + shiftY, highlight);
    }
    return;
  }
  const big = pose === "listen0" || pose === "listen1";
  const lookUp = pose === "think0" || pose === "think1";
  for (const cx of [lx, rx]) {
    if (big) {
      c.rect(cx - 2, ey - 2, 4, 4, eyeColor);
      c.px(cx - 1, ey - 1, highlight);
      c.px(cx + 1, ey + 1, highlight);
    } else {
      c.rect(cx - 1, ey - 1, 3, 3, eyeColor);
      if (lookUp) {
        c.px(cx + 1, ey - 1, highlight);
      } else {
        c.px(cx - 1, ey - 1, highlight);
      }
    }
  }
}

function drawMouth(c, pose, dy, lineColor, innerColor, y = 24) {
  const my = y + dy;
  if (pose === "speak0") {
    c.rect(23, my, 2, 2, innerColor);
    c.px(23, my, lineColor);
  } else if (pose === "speak1") {
    c.rect(22, my, 4, 2, lineColor);
    c.rect(22, my + 1, 4, 2, innerColor);
    c.hline(23, 24, my + 2, innerColor);
  } else if (pose === "speak2") {
    c.hline(21, 26, my, lineColor);
    c.rect(22, my + 1, 4, 2, innerColor);
  } else if (pose === "tap0" || pose === "tap1") {
    c.hline(21, 26, my, lineColor);
    c.rect(22, my + 1, 4, 2, innerColor);
    c.px(22, my - 1, lineColor);
    c.px(25, my - 1, lineColor);
  } else {
    // Gentle cute w/u smile
    c.px(21, my, lineColor);
    c.px(22, my + 1, lineColor);
    c.px(23, my, lineColor);
    c.px(24, my, lineColor);
    c.px(25, my + 1, lineColor);
    c.px(26, my, lineColor);
  }
}

function drawBlush(c, dy, color, y = 23) {
  c.rect(13, y + dy, 3, 2, color);
  c.rect(32, y + dy, 3, 2, color);
}

function drawCat(c, t, pose, dy) {
  const fur = "#f0a25a";
  const furDark = "#c47135";
  const cream = t.cream;
  const o = t.outline;
  const tailLift = pose === "idle1" || pose === "tap0" || pose === "tap1" ? -2 : 0;

  // Tail (curls up on right side)
  c.line(31, 38 + dy, 37, 36 + dy, fur);
  c.line(37, 36 + dy, 40, 31 + dy + tailLift, fur);
  c.circle(40, 30 + dy + tailLift, 2, furDark);
  c.circle(37, 35 + dy, 1.5, fur);

  // Body & paws
  c.ellipse(24, 35 + dy, 9, 7, fur);
  c.ellipse(24, 36 + dy, 6, 5, cream);
  c.ellipse(18, 41 + dy, 3, 2, cream);
  c.ellipse(30, 41 + dy, 3, 2, cream);
  // Arms
  const armY = pose === "tap0" || pose === "tap1" ? -4 : 0;
  c.ellipse(15, 34 + dy + armY, 2.5, 3.5, fur);
  c.ellipse(33, 34 + dy + armY, 2.5, 3.5, fur);

  // Triangular ears
  c.triangle(11, 18 + dy, 13, 8 + dy, 21, 14 + dy, fur);
  c.triangle(36, 18 + dy, 34, 8 + dy, 26, 14 + dy, fur);
  c.triangle(13, 16 + dy, 14, 11 + dy, 19, 14 + dy, t.pink);
  c.triangle(34, 16 + dy, 33, 11 + dy, 28, 14 + dy, t.pink);

  // Head
  c.ellipse(24, 20 + dy, 12.5, 9.5, fur);
  // Muzzle cream
  c.ellipse(24, 24 + dy, 5.5, 3.5, cream);
  // Tabby forehead stripes
  c.vline(24, 11 + dy, 14 + dy, furDark);
  c.vline(21, 12 + dy, 14 + dy, furDark);
  c.vline(27, 12 + dy, 14 + dy, furDark);
  // Side cheek stripes
  c.hline(12, 14, 21 + dy, furDark);
  c.hline(33, 35, 21 + dy, furDark);

  c.outline(o);

  // Whiskers
  c.hline(8, 11, 21 + dy, o);
  c.hline(8, 11, 23 + dy, o);
  c.hline(36, 39, 21 + dy, o);
  c.hline(36, 39, 23 + dy, o);

  drawBlush(c, dy, t.blush, 22);
  drawEyes(c, pose, dy, o, "#ffffff", 19, 18, 29);
  // Tiny pink nose
  c.hline(23, 24, 22 + dy, t.pink);
  drawMouth(c, pose, dy, o, t.pink, 24);
}

function drawPanda(c, t, pose, dy) {
  // Hand-drawn charcoal-ink Panda BB pixel style: warm paper-white fur,
  // fuzzy ink-black ears & tilted teardrop eye patches, big sitting paws,
  // sleepy Z.. curl in thinking, roly-poly playful lean in speaking, and ink '' ticks.
  const white = t.white;
  const furShade = "#ded7cb";
  const ink = "#1e1f27";
  const charcoal = "#3d404f";
  const rim = "#6e7387"; // crisp fuzzy-ink contour so black ears & paws pop on dark AMOLED
  const accentInk = "#9ea7bd"; // visible on both pitch-black AMOLED and warm paper preview
  const isSleepy = pose === "think0" || pose === "think1";
  const isPlayful = pose === "speak0" || pose === "speak1" || pose === "speak2";
  const isHappyTap = pose === "tap0" || pose === "tap1";
  const headY = isSleepy ? dy + 2 : dy;
  const pawLift = isHappyTap ? -4 : isPlayful ? -1 : 0;

  // Fluffy round charcoal ears perched high-outward like the ink sketch
  c.ellipse(12, 12 + headY, 4.4, 4.0, ink);
  c.ellipse(36, 12 + headY, 4.4, 4.0, ink);
  // Fuzzy brush texture pixels on outer ears
  c.px(8, 10 + headY, charcoal);
  c.px(9, 8 + headY, rim);
  c.px(11, 8 + headY, rim);
  c.px(14, 8 + headY, charcoal);
  c.px(39, 10 + headY, charcoal);
  c.px(38, 8 + headY, rim);
  c.px(36, 8 + headY, rim);
  c.px(33, 8 + headY, charcoal);

  // Roly-poly baby panda body matching the sketch's 3 full-body poses
  if (isSleepy) {
    // Bottom-left sketch: curled-up drowsy panda resting chin on chubby black paws
    c.ellipse(24, 35 + dy, 13.5, 7.2, ink);
    c.ellipse(24, 37 + dy, 8.2, 4.5, charcoal);
    c.ellipse(24, 38 + dy, 6.2, 3.2, white);
    // Tucked-in chunky front paws cradling chin
    c.ellipse(14, 37 + dy, 5.2, 4.2, ink);
    c.ellipse(34, 37 + dy, 5.2, 4.2, ink);
    c.px(11, 35 + dy, rim);
    c.px(36, 35 + dy, rim);
    c.ellipse(19, 39 + dy, 4.2, 2.8, ink);
    c.ellipse(29, 39 + dy, 4.2, 2.8, ink);
  } else if (isPlayful) {
    // Bottom-right sketch: chubby side-turned panda with white back hump & wide black saddle
    c.ellipse(21, 34 + dy, 12.2, 8.0, white);
    c.ellipse(21, 37 + dy, 10.5, 4.6, furShade);
    // Bold black shoulder/chest saddle band & chunky crawling paws
    c.ellipse(25, 34 + dy, 8.8, 7.6, ink);
    c.ellipse(14, 39 + dy, 4.4, 3.6, ink);
    c.ellipse(24, 41 + dy + pawLift, 4.4, 3.2, ink);
    c.ellipse(33, 40 + dy, 4.2, 3.2, ink);
    c.px(12, 38 + dy, rim);
    c.px(22, 41 + dy + pawLift, rim);
    c.px(33, 40 + dy, rim);
    // Soft white cheek/belly peek
    c.ellipse(19, 35 + dy, 3.6, 3.0, white);
  } else {
    // Top-right sketch: adorable roly-poly sitting Panda BB hugging paws with big oval hind feet
    c.ellipse(24, 34 + dy, 11.2, 7.8, ink);
    c.ellipse(24, 36 + dy, 7.6, 5.8, white);
    c.ellipse(24, 39 + dy, 6.0, 2.8, furShade);
    // Arms wrapped softly across chest / raised on tap
    c.ellipse(15, 32 + dy + pawLift, 3.6, 4.4, ink);
    c.ellipse(33, 32 + dy + pawLift, 3.6, 4.4, ink);
    if (!isHappyTap) {
      c.ellipse(20, 34 + dy, 3.6, 2.8, ink);
      c.ellipse(28, 34 + dy, 3.6, 2.8, ink);
    }
    // Iconic big round black sitting hind feet from top-right sketch
    c.ellipse(15, 41 + dy, 4.8, 3.6, ink);
    c.ellipse(33, 41 + dy, 4.8, 3.6, ink);
    c.px(13, 40 + dy, rim);
    c.px(14, 39 + dy, charcoal);
    c.px(34, 40 + dy, rim);
    c.px(33, 39 + dy, charcoal);
  }

  // Wide chubby fluffy white head (matches top-left portrait!)
  c.ellipse(24, 20 + headY, 12.8, 9.6, white);
  // Subtle warm chin & cheek shading
  c.ellipse(24, 27 + headY, 8.8, 2.2, furShade);
  // Crisp charcoal-ink outline + subtle hand-drawn fuzzy pixels
  c.outline(ink);
  // Subtle charcoal-rim highlight around outer ears & paws so silhouette stays crisp on AMOLED
  c.px(9, 12 + headY, charcoal);
  c.px(10, 9 + headY, rim);
  c.px(13, 8 + headY, rim);
  c.px(39, 12 + headY, charcoal);
  c.px(38, 9 + headY, rim);
  c.px(35, 8 + headY, rim);
  c.px(11, 22 + headY, rim);
  c.px(37, 22 + headY, rim);
  c.px(19, 10 + headY, charcoal);
  c.px(29, 10 + headY, charcoal);
  if (!isSleepy && !isPlayful) {
    c.hline(13, 17, 44 + dy, charcoal);
    c.hline(31, 35, 44 + dy, charcoal);
    c.px(11, 41 + dy, rim);
    c.px(37, 41 + dy, rim);
  }

  // Signature tilted teardrop/oval charcoal eye patches (angled inward at top, wider at bottom)
  c.ellipse(18, 20 + headY, 3.6, 4.1, ink);
  c.px(19, 16 + headY, ink);
  c.px(15, 22 + headY, ink);
  c.px(16, 23 + headY, ink);
  c.ellipse(30, 20 + headY, 3.6, 4.1, ink);
  c.px(29, 16 + headY, ink);
  c.px(33, 22 + headY, ink);
  c.px(32, 23 + headY, ink);

  // Expressive eyes tailored to each sketch pose
  if (isSleepy) {
    // Peaceful sleepy closed arcs
    c.hline(17, 19, 21 + headY, "#ffffff");
    c.px(16, 20 + headY, "#cfc9c0");
    c.hline(29, 31, 21 + headY, "#ffffff");
    c.px(32, 20 + headY, "#cfc9c0");
  } else if (pose === "blink") {
    c.hline(17, 19, 20 + headY, "#ffffff");
    c.hline(29, 31, 20 + headY, "#ffffff");
  } else if (isHappyTap) {
    for (const cx of [18, 30]) {
      c.px(cx - 1, 20 + headY, "#ffffff");
      c.px(cx, 19 + headY, "#ffffff");
      c.px(cx + 1, 20 + headY, "#ffffff");
    }
  } else if (pose === "listen0" || pose === "listen1") {
    for (const cx of [18, 30]) {
      c.rect(cx - 1, 18 + headY, 3, 3, "#ffffff");
      c.px(cx, 19 + headY, ink);
      c.px(cx - 1, 18 + headY, "#8eeaff");
    }
  } else {
    // Classic sweet ink-panda eyes with bright specular catchlight
    c.rect(18, 19 + headY, 2, 2, "#ffffff");
    c.px(19, 20 + headY, "#c8e8ff");
    c.rect(29, 19 + headY, 2, 2, "#ffffff");
    c.px(30, 20 + headY, "#c8e8ff");
  }

  // Soft rosy cheeks (subtle on classic charcoal palette)
  drawBlush(c, headY, t.blush, 23);

  // Characteristic tiny inverted-triangle ink nose (like top-left sketch!)
  c.hline(23, 25, 22 + headY, ink);
  c.px(24, 23 + headY, ink);

  // Wide gentle curved ink smile matching top-left portrait
  if (pose === "speak1" || pose === "speak2") {
    c.hline(22, 26, 25 + headY, ink);
    c.rect(23, 26 + headY, 3, 2, t.pink);
  } else if (pose === "speak0") {
    c.rect(23, 25 + headY, 2, 2, t.pink);
    c.px(23, 25 + headY, ink);
  } else {
    c.px(20, 24 + headY, ink);
    c.px(21, 25 + headY, ink);
    c.hline(22, 26, 26 + headY, ink);
    c.px(27, 25 + headY, ink);
    c.px(28, 24 + headY, ink);
    c.px(24, 24 + headY, ink);
  }

  // Hand-drawn charcoal sketch accents: Z.. when sleepy, cute '' joy ticks when idle/happy
  if (isSleepy) {
    const zy = pose === "think1" ? 5 : 6;
    const zc = accentInk;
    c.hline(5, 9, zy, zc);
    c.px(8, zy + 1, zc);
    c.px(7, zy + 2, zc);
    c.px(6, zy + 3, zc);
    c.hline(5, 9, zy + 4, zc);
    c.px(11, zy + 4, t.wave);
  } else if (pose === "idle0" || pose === "idle1" || isPlayful) {
    const ty = pose === "idle1" || pose === "speak1" ? 5 : 6;
    const tick = accentInk;
    // Double ink motion ticks '' above right ear (from top-left & top-right sketches!)
    c.line(40, ty + 2, 41, ty, tick);
    c.line(42, ty + 3, 44, ty + 1, tick);
    if (isPlayful) {
      c.line(6, 30 + dy, 7, 28 + dy, tick);
      c.line(8, 31 + dy, 9, 29 + dy, tick);
    }
  }
}

function drawShiba(c, t, pose, dy) {
  const tan = "#e3953c";
  const tanDark = "#b86b24";
  const cream = t.cream;
  const o = t.outline;
  const tailLift = pose === "idle1" || pose === "tap0" || pose === "tap1" ? -2 : 0;

  // Iconic curled fluffy tail
  c.circle(36, 35 + dy + tailLift, 4, tan);
  c.circle(37, 34 + dy + tailLift, 2, cream);
  c.px(36, 34 + dy + tailLift, tanDark);

  // Body
  c.ellipse(24, 35 + dy, 9.5, 7, tan);
  c.ellipse(24, 36 + dy, 6.5, 5.2, cream);
  c.ellipse(18, 41 + dy, 3, 2.2, cream);
  c.ellipse(30, 41 + dy, 3, 2.2, cream);
  const armY = pose === "tap0" || pose === "tap1" ? -4 : 0;
  c.ellipse(15, 34 + dy + armY, 2.5, 3.5, tan);
  c.ellipse(33, 34 + dy + armY, 2.5, 3.5, tan);

  // Perky Shiba triangular ears
  c.triangle(10, 19 + dy, 12, 8 + dy, 20, 13 + dy, tan);
  c.triangle(37, 19 + dy, 35, 8 + dy, 27, 13 + dy, tan);
  c.triangle(13, 17 + dy, 14, 11 + dy, 18, 14 + dy, cream);
  c.triangle(34, 17 + dy, 33, 11 + dy, 29, 14 + dy, cream);

  // Fluffy round cheeks & head
  c.ellipse(24, 20 + dy, 13, 9.5, tan);
  // Cream Shiba face mask (chubby cheeks + muzzle)
  c.ellipse(17, 24 + dy, 5.5, 3.8, cream);
  c.ellipse(30, 24 + dy, 5.5, 3.8, cream);
  c.ellipse(24, 24 + dy, 6.5, 4.2, cream);
  // Iconic white Shiba eyebrow dots ("豆眉")
  c.rect(17, 15 + dy, 3, 2, cream);
  c.rect(28, 15 + dy, 3, 2, cream);

  c.outline(o);

  drawBlush(c, dy, t.blush, 23);
  drawEyes(c, pose, dy, o, "#ffffff", 20, 18, 29);

  // Dark dog nose & happy tongue when speaking/tapped
  c.rect(23, 22 + dy, 2, 2, o);
  c.px(23, 22 + dy, "#5d5a68");
  drawMouth(c, pose, dy, o, "#ff7898", 24);
  if (pose === "idle0" || pose === "idle1" || pose === "tap0" || pose === "tap1") {
    c.rect(23, 26 + dy, 2, 2, "#ff7898");
  }
}

function drawRedPanda(c, t, pose, dy) {
  const rust = "#c9532c";
  const rustLight = "#e87842";
  const dark = "#3d2220";
  const cream = t.cream;
  const o = t.outline;
  const tailLift = pose === "idle1" || pose === "tap0" || pose === "tap1" ? -2 : 0;

  // Iconic big fluffy striped tail ("九節尾") peeking out the right!
  c.ellipse(37, 36 + dy + tailLift, 6.5, 3.6, rust);
  c.rect(33, 33 + dy + tailLift, 2, 6, cream);
  c.rect(37, 33 + dy + tailLift, 2, 6, cream);
  c.circle(42, 35 + dy + tailLift, 2.5, dark);

  // Body & dark reddish-brown paws (warm inner highlight so belly reads on dark AMOLED)
  c.ellipse(23, 35 + dy, 9, 7, rust);
  c.ellipse(23, 36 + dy, 5.5, 4.8, dark);
  c.ellipse(23, 36 + dy, 3, 2.5, "#5c3329");
  c.ellipse(17, 41 + dy, 3, 2.2, dark);
  c.ellipse(29, 41 + dy, 3, 2.2, dark);
  const armY = pose === "tap0" || pose === "tap1" ? -4 : 0;
  c.ellipse(14, 34 + dy + armY, 2.6, 3.4, dark);
  c.ellipse(31, 34 + dy + armY, 2.6, 3.4, dark);

  // Rounded ears with cream rims
  c.circle(13, 12 + dy, 4.2, cream);
  c.circle(34, 12 + dy, 4.2, cream);
  c.circle(13, 12 + dy, 2.5, dark);
  c.circle(34, 12 + dy, 2.5, dark);

  // Fluffy rust head
  c.ellipse(24, 20 + dy, 12.8, 9.2, rust);
  c.ellipse(24, 15 + dy, 8, 3, rustLight);
  // Cream eyebrow spots, cheeks & muzzle
  c.rect(17, 15 + dy, 3, 2, cream);
  c.rect(28, 15 + dy, 3, 2, cream);
  c.ellipse(13, 23 + dy, 3.5, 2.8, cream);
  c.ellipse(34, 23 + dy, 3.5, 2.8, cream);
  c.ellipse(24, 24 + dy, 5.5, 3.4, cream);
  // Iconic reddish-brown tear stripes under eyes (kept cleanly below eye line)
  c.vline(18, 23 + dy, 26 + dy, dark);
  c.vline(19, 23 + dy, 25 + dy, dark);
  c.vline(29, 23 + dy, 26 + dy, dark);
  c.vline(28, 23 + dy, 25 + dy, dark);

  c.outline(o);

  drawEyes(c, pose, dy, o, "#ffffff", 20, 18, 29);
  drawBlush(c, dy, t.blush, 23);
  c.rect(23, 22 + dy, 2, 2, dark);
  drawMouth(c, pose, dy, dark, t.pink, 24);
}

function drawAstronaut(c, t, pose, dy) {
  const suit = t.white;
  const shade = "#c9d4e8";
  const metal = t.metal;
  const visor = t.visor;
  const glow = t.visorGlow;
  const o = t.outline;
  const armY = pose === "tap0" || pose === "tap1" ? -4 : 0;

  // Mini jetpack + puff stars when jumping/listening
  c.rect(11, 31 + dy, 4, 8, metal);
  c.rect(33, 31 + dy, 4, 8, metal);
  if (pose === "tap0" || pose === "tap1" || pose === "idle1") {
    c.px(12, 40 + dy, t.sparkle);
    c.px(35, 40 + dy, t.sparkle);
    c.px(13, 41 + dy, glow);
    c.px(34, 41 + dy, glow);
  }

  // Helmet antenna
  c.vline(24, 5 + dy, 9 + dy, metal);
  c.circle(24, 5 + dy, 1.5, pose === "listen0" || pose === "listen1" ? glow : t.accentLight);

  // Chibi space suit body
  c.ellipse(24, 35 + dy, 8.8, 6.8, suit);
  c.rect(18, 31 + dy, 12, 4, shade);
  // Boots
  c.ellipse(18, 41 + dy, 3.2, 2.3, metal);
  c.ellipse(30, 41 + dy, 3.2, 2.3, metal);
  // Arms
  c.ellipse(15, 34 + dy + armY, 2.4, 3.4, suit);
  c.ellipse(33, 34 + dy + armY, 2.4, 3.4, suit);
  c.px(14, 36 + dy + armY, metal);
  c.px(33, 36 + dy + armY, metal);

  // Big glossy round space helmet
  c.ellipse(24, 20 + dy, 12.8, 10.2, suit);
  c.outline(o);

  // Collar ring & chest badge
  c.hline(16, 31, 29 + dy, metal);
  c.rect(20, 32 + dy, 8, 5, shade);
  c.px(21, 33 + dy, t.accentLight);
  c.px(23, 33 + dy, t.sparkle);
  c.px(25, 33 + dy, glow);
  c.hline(21, 26, 35 + dy, metal);

  // Deep glossy visor
  c.ellipse(24, 20 + dy, 9.2, 6.8, visor);
  // Visor rim glint
  c.hline(18, 22, 14 + dy, "#ffffff");
  c.px(17, 15 + dy, "#ffffff");
  c.px(16, 16 + dy, glow);

  // Cute glowing LED pixel eyes inside visor
  drawEyes(c, pose, dy, glow, "#ffffff", 20, 19, 28, true);
  // Subtle glowing smile inside visor
  if (pose === "speak1" || pose === "speak2") {
    c.rect(22, 23 + dy, 4, 2, glow);
  } else if (pose === "speak0") {
    c.rect(23, 23 + dy, 2, 2, glow);
  } else {
    c.px(22, 24 + dy, glow);
    c.hline(23, 24, 24 + dy, glow);
    c.px(25, 24 + dy, glow);
  }
}

function drawHat(c, t, hat, dy) {
  if (hat === "none") return;
  const o = t.outline;
  if (hat === "bucket") {
    c.hline(13, 34, 12 + dy, t.hatMain);
    c.hline(14, 33, 11 + dy, t.hatMain);
    c.rect(16, 7 + dy, 16, 4, t.hatMain);
    c.hline(17, 30, 6 + dy, t.hatMain);
    c.hline(16, 31, 10 + dy, t.hatBand);
    c.hline(13, 34, 13 + dy, o);
    c.vline(15, 7 + dy, 11 + dy, o);
    c.vline(32, 7 + dy, 11 + dy, o);
    c.hline(16, 31, 5 + dy, o);
    return;
  }
  if (hat === "crown") {
    c.rect(17, 9 + dy, 14, 4, t.gold);
    c.triangle(17, 9 + dy, 17, 5 + dy, 21, 9 + dy, t.gold);
    c.triangle(21, 9 + dy, 24, 4 + dy, 27, 9 + dy, t.gold);
    c.triangle(27, 9 + dy, 30, 5 + dy, 30, 9 + dy, t.gold);
    c.hline(17, 30, 12 + dy, t.goldDark);
    c.px(24, 10 + dy, t.accentLight);
    c.px(20, 10 + dy, t.wave);
    c.px(28, 10 + dy, t.wave);
    c.px(24, 4 + dy, "#fff6cc");
    c.hline(17, 30, 13 + dy, o);
    return;
  }
  if (hat === "catears") {
    c.hline(15, 32, 10 + dy, o);
    c.hline(15, 32, 11 + dy, t.hatBand);
    // Left & right glowing cat-ear clips
    c.triangle(14, 10 + dy, 15, 4 + dy, 20, 10 + dy, o);
    c.triangle(15, 9 + dy, 16, 6 + dy, 19, 9 + dy, t.accentLight);
    c.triangle(33, 10 + dy, 32, 4 + dy, 27, 10 + dy, o);
    c.triangle(32, 9 + dy, 31, 6 + dy, 28, 9 + dy, t.accentLight);
    return;
  }
  if (hat === "santa") {
    c.triangle(15, 11 + dy, 26, 3 + dy, 32, 11 + dy, t.accent);
    c.triangle(26, 3 + dy, 35, 8 + dy, 30, 8 + dy, t.accent);
    c.hline(25, 30, 5 + dy, t.accentLight);
    // Fluffy white brim & pom-pom
    c.rect(14, 10 + dy, 20, 3, t.white);
    c.circle(36, 8 + dy, 2, t.white);
    c.hline(14, 33, 13 + dy, o);
  }
}

function drawWear(c, t, wear, dy) {
  if (wear === "none") return;
  const o = t.outline;
  if (wear === "shades") {
    // Cool pixel sunglasses with crisp slate rim so they pop even over dark visors
    const rim = "#5b6c94";
    c.hline(13, 34, 18 + dy, rim);
    c.rect(14, 18 + dy, 8, 5, "#191c2b");
    c.rect(26, 18 + dy, 8, 5, "#191c2b");
    c.hline(14, 21, 18 + dy, rim);
    c.hline(26, 33, 18 + dy, rim);
    c.hline(22, 25, 19 + dy, rim);
    c.hline(15, 20, 23 + dy, rim);
    c.hline(27, 32, 23 + dy, rim);
    // Bright diagonal lens glints
    c.px(16, 19 + dy, "#ffffff");
    c.px(17, 20 + dy, "#9be8ff");
    c.px(18, 21 + dy, "#52d1ff");
    c.px(28, 19 + dy, "#ffffff");
    c.px(29, 20 + dy, "#9be8ff");
    c.px(30, 21 + dy, "#52d1ff");
    return;
  }
  if (wear === "glasses") {
    const frame = t.goldDark;
    // Left lens frame
    c.hline(15, 20, 17 + dy, frame);
    c.hline(15, 20, 22 + dy, frame);
    c.vline(14, 18 + dy, 21 + dy, frame);
    c.vline(21, 18 + dy, 21 + dy, frame);
    // Right lens frame
    c.hline(27, 32, 17 + dy, frame);
    c.hline(27, 32, 22 + dy, frame);
    c.vline(26, 18 + dy, 21 + dy, frame);
    c.vline(33, 18 + dy, 21 + dy, frame);
    // Bridge & subtle glint
    c.hline(22, 25, 19 + dy, frame);
    c.px(16, 18 + dy, "#e8fbff");
    c.px(28, 18 + dy, "#e8fbff");
    return;
  }
  if (wear === "bowtie") {
    c.rect(19, 29 + dy, 4, 4, t.accent);
    c.rect(25, 29 + dy, 4, 4, t.accent);
    c.rect(22, 29 + dy, 4, 3, t.accentLight);
    c.px(23, 30 + dy, t.accentDark);
    c.px(24, 30 + dy, t.white);
    c.hline(19, 28, 33 + dy, o);
    return;
  }
  if (wear === "scarf") {
    c.rect(14, 28 + dy, 20, 4, t.accent);
    c.hline(14, 33, 29 + dy, t.cream);
    c.hline(14, 33, 31 + dy, t.accentDark);
    // Hanging tail with stripes
    c.rect(28, 32 + dy, 5, 7, t.accent);
    c.hline(28, 32, 34 + dy, t.cream);
    c.hline(28, 32, 37 + dy, t.cream);
    c.px(28, 39 + dy, t.accentLight);
    c.px(30, 39 + dy, t.accentLight);
    c.px(32, 39 + dy, t.accentLight);
  }
}

function drawHeart(c, x, y, color, hi) {
  c.px(x - 1, y - 1, color);
  c.px(x + 1, y - 1, color);
  c.hline(x - 2, x + 2, y, color);
  c.hline(x - 1, x + 1, y + 1, color);
  c.px(x, y + 2, color);
  c.px(x - 1, y, hi);
}

function drawSparkle(c, x, y, color) {
  c.px(x, y, color);
  c.px(x - 1, y, color);
  c.px(x + 1, y, color);
  c.px(x, y - 1, color);
  c.px(x, y + 1, color);
}

function drawActionEffects(c, t, pose) {
  if (pose === "listen0") {
    c.vline(5, 18, 22, t.wave);
    c.px(6, 17, t.wave);
    c.px(6, 23, t.wave);
    c.vline(42, 18, 22, t.wave);
    c.px(41, 17, t.wave);
    c.px(41, 23, t.wave);
    return;
  }
  if (pose === "listen1") {
    c.vline(5, 18, 22, t.wave);
    c.px(6, 17, t.wave);
    c.px(6, 23, t.wave);
    c.vline(2, 16, 24, t.wave);
    c.px(3, 15, t.wave);
    c.px(3, 25, t.wave);
    c.vline(42, 18, 22, t.wave);
    c.px(41, 17, t.wave);
    c.px(41, 23, t.wave);
    c.vline(45, 16, 24, t.wave);
    c.px(44, 15, t.wave);
    c.px(44, 25, t.wave);
    return;
  }
  if (pose === "think0") {
    c.circle(38, 12, 1.2, t.thought);
    c.circle(41, 8, 2, t.thought);
    c.px(41, 7, t.wave);
    return;
  }
  if (pose === "think1") {
    c.circle(38, 12, 1.2, t.thought);
    c.circle(41, 8, 1.8, t.thought);
    c.circle(43, 4, 2.8, t.thought);
    c.px(43, 3, t.wave);
    c.px(44, 4, t.wave);
    c.px(43, 5, t.wave);
    return;
  }
  if (pose === "speak0") {
    c.circle(40, 22, 1.2, t.wave);
    return;
  }
  if (pose === "speak1") {
    c.vline(41, 18, 22, t.sparkle);
    c.hline(41, 43, 18, t.sparkle);
    c.circle(40, 23, 1.3, t.sparkle);
    c.px(39, 17, t.wave);
    return;
  }
  if (pose === "speak2") {
    c.vline(42, 15, 20, t.wave);
    c.hline(42, 44, 15, t.wave);
    c.circle(41, 20, 1.3, t.wave);
    c.px(39, 22, t.sparkle);
    c.px(44, 22, t.sparkle);
    return;
  }
  if (pose === "tap0") {
    drawHeart(c, 8, 10, t.heart, "#ffc4d9");
    drawSparkle(c, 40, 11, t.sparkle);
    return;
  }
  if (pose === "tap1") {
    drawHeart(c, 8, 7, t.heart, "#ffc4d9");
    drawHeart(c, 40, 9, t.heart, "#ffc4d9");
    drawSparkle(c, 10, 18, t.sparkle);
    drawSparkle(c, 39, 20, t.sparkle);
    drawSparkle(c, 24, 3, t.wave);
  }
}

function validateSelection(pet, hat, wear, palette) {
  if (!PETS.includes(pet)) throw new Error(`unknown_pet: ${pet}`);
  if (!HATS.includes(hat)) throw new Error(`unknown_hat: ${hat}`);
  if (!WEARS.includes(wear)) throw new Error(`unknown_wear: ${wear}`);
  if (!PALETTES.includes(palette)) throw new Error(`unknown_palette: ${palette}`);
}

const PET_DRAWERS = Object.freeze({
  cat: drawCat,
  panda: drawPanda,
  shiba: drawShiba,
  red_panda: drawRedPanda,
  astronaut: drawAstronaut,
});

/**
 * Render all 5 interactive action sequences for a pet customization at 48x48 RGBA.
 * @param {{ pet?: string, hat?: string, wear?: string, palette?: string }} [options]
 * @returns {Array<{ actionId: number, name: string, loop: boolean, frames: Array<{ rgba: Uint8ClampedArray, durationMs: number }> }>}
 */
export function renderPetActions({
  pet = "panda",
  hat = "none",
  wear = "none",
  palette = "classic",
} = {}) {
  validateSelection(pet, hat, wear, palette);
  const theme = THEMES[palette];
  const drawPet = PET_DRAWERS[pet];

  return ACTION_SPECS.map((spec) => ({
    actionId: spec.actionId,
    name: spec.name,
    loop: spec.loop,
    frames: spec.frames.map(({ durationMs, dy, pose }) => {
      const canvas = new PixelCanvas(PET_SIZE, PET_SIZE);
      drawPet(canvas, theme, pose, dy);
      drawWear(canvas, theme, wear, dy);
      drawHat(canvas, theme, hat, dy);
      drawActionEffects(canvas, theme, pose);
      return { rgba: canvas.rgba, durationMs };
    }),
  }));
}

/**
 * Compile a customized pet avatar directly into an unbound MSPIX02 binary pack.
 * @param {{ pet?: string, hat?: string, wear?: string, palette?: string, maxColors?: number }} [options]
 * @returns {{ pack: Uint8Array, actions: ReturnType<typeof renderPetActions> }}
 */
export function compilePetPack({
  pet = "panda",
  hat = "none",
  wear = "none",
  palette = "classic",
  maxColors = 24,
} = {}) {
  const actions = renderPetActions({ pet, hat, wear, palette });
  const pack = encodeMspix02({
    width: PET_SIZE,
    height: PET_SIZE,
    actions,
    maxColors,
  });
  return { pack, actions };
}
