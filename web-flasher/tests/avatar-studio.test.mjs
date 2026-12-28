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

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import test from "node:test";
import { fileURLToPath } from "node:url";

import { MAX_PACK_BYTES, decodeMspix } from "../avatar-pack.js";
import {
  DEFAULT_SUBJECT,
  GEMINI_URL,
  SHEET_ACTIONS,
  STYLE_PRESETS,
  buildAvatarPrompt,
  buildChatGptUrl,
  compileActionSlots,
  isMspixBytes,
  prepareFrameRgba,
  removeWhiteHighRes,
  sliceSpriteSheet3x2,
  syncStyleInPrompt,
  syncSubjectInPrompt,
} from "../avatar-studio.js";

const REPO_ROOT = fileURLToPath(new URL("../../", import.meta.url));

function findPythonWithAvatarPixel() {
  const candidates = [
    process.env.PYTHON,
    "python",
    "python3",
    ...(process.platform === "win32"
      ? [
          "C:\\Python314\\python.exe",
          "C:\\Python312\\python.exe",
          "C:\\Python313\\python.exe",
        ]
      : []),
  ].filter(Boolean);
  for (const candidate of candidates) {
    try {
      execFileSync(
        candidate,
        ["-c", "import sys; sys.path.insert(0, sys.argv[1]); import avatar_pixel", REPO_ROOT],
        { stdio: "pipe" },
      );
      return candidate;
    } catch {}
  }
  throw new Error("No Python interpreter with Pillow/avatar_pixel found");
}

const PYTHON = findPythonWithAvatarPixel();

function validatePackWithPython(pack) {
  const script = [
    "import base64, json, sys",
    "sys.path.insert(0, sys.argv[1])",
    "from avatar_pixel import validate_pack",
    "raw = base64.b64decode(sys.stdin.read().strip())",
    "print(json.dumps(validate_pack(raw)))",
  ].join("\n");
  const out = execFileSync(PYTHON, ["-c", script, REPO_ROOT], {
    input: Buffer.from(pack).toString("base64"),
    encoding: "utf8",
  });
  return JSON.parse(out);
}

function makeWhiteCanvas(width, height) {
  const rgba = new Uint8ClampedArray(width * height * 4);
  rgba.fill(255);
  return rgba;
}

function fillRect(rgba, width, x0, y0, w, h, r, g, b, a = 255) {
  for (let y = y0; y < y0 + h; y++) {
    for (let x = x0; x < x0 + w; x++) {
      const o = (y * width + x) * 4;
      rgba[o] = r;
      rgba[o + 1] = g;
      rgba[o + 2] = b;
      rgba[o + 3] = a;
    }
  }
}

function makeSyntheticSheet(width, height) {
  const rgba = makeWhiteCanvas(width, height);
  // 6 distinctly colored sprites arranged in 3x2, with row 1 intentionally shifted
  // slightly right to verify independent per-row white-gutter detection.
  const colors = [
    [245, 200, 40],
    [230, 80, 80],
    [80, 170, 240],
    [70, 200, 110],
    [235, 130, 210],
    [245, 145, 50],
  ];
  const cellW = Math.floor(width / 3);
  const cellH = Math.floor(height / 2);
  const spriteW = Math.floor(cellW * 0.52);
  const spriteH = Math.floor(cellH * 0.56);

  for (let i = 0; i < 6; i++) {
    const row = Math.floor(i / 3);
    const col = i % 3;
    const shiftX = row === 1 ? Math.floor(cellW * 0.06) : -Math.floor(cellW * 0.04);
    const sx = Math.max(8, Math.min(width - spriteW - 8, col * cellW + Math.floor((cellW - spriteW) / 2) + shiftX));
    const sy = row * cellH + Math.floor((cellH - spriteH) / 2);
    const [r, g, b] = colors[i];
    // Dark outline + colored body + tiny white eye highlight
    fillRect(rgba, width, sx, sy, spriteW, spriteH, 45, 32, 24);
    fillRect(rgba, width, sx + 4, sy + 4, spriteW - 8, spriteH - 8, r, g, b);
    fillRect(rgba, width, sx + 12, sy + 12, 4, 4, 255, 255, 255);
  }
  return { rgba, colors };
}

test("AI prompt builder syncs subject and style while preserving custom edits", () => {
  assert.equal(GEMINI_URL, "https://gemini.google.com/app");
  assert.deepEqual(SHEET_ACTIONS, ["idle", "listening", "thinking", "speaking", "happy", "tap"]);
  assert.ok(STYLE_PRESETS.sticker && STYLE_PRESETS.pixel && STYLE_PRESETS.clay);

  const p0 = buildAvatarPrompt();
  assert.ok(p0.startsWith("Generate an image:"));
  assert.ok(p0.includes(`Subject: ${DEFAULT_SUBJECT}`));
  assert.ok(p0.includes("#FFFFFF"));

  const custom = `${buildAvatarPrompt({ subject: "orange tabby", style: "sticker" })}\nExtra rule: wearing tiny red scarf.`;
  const withNewSubject = syncSubjectInPrompt(custom, "香港菠蘿包精靈");
  assert.ok(withNewSubject.includes("Subject: 香港菠蘿包精靈"));
  assert.ok(withNewSubject.includes("Extra rule: wearing tiny red scarf."));

  const withPixel = syncStyleInPrompt(withNewSubject, "pixel");
  assert.ok(withPixel.includes(STYLE_PRESETS.pixel));
  assert.ok(withPixel.includes("Subject: 香港菠蘿包精靈"));
  assert.ok(withPixel.includes("Extra rule: wearing tiny red scarf."));

  const chatUrl = buildChatGptUrl(withPixel);
  assert.ok(chatUrl.startsWith("https://chatgpt.com/?q="));
  assert.equal(decodeURIComponent(chatUrl.slice("https://chatgpt.com/?q=".length)), withPixel.trim());
});

test("sliceSpriteSheet3x2 slices both 1:1 and 3:2 sheets with shifted rows cleanly", () => {
  for (const [w, h] of [[300, 300], [360, 240]]) {
    const { rgba, colors } = makeSyntheticSheet(w, h);
    const sliced = sliceSpriteSheet3x2(rgba, w, h);
    assert.equal(sliced.cells.length, 6);
    assert.deepEqual(sliced.cells.map((c) => c.action), SHEET_ACTIONS);
    assert.ok(sliced.maxSide > 20);
    for (let i = 0; i < 6; i++) {
      const cell = sliced.cells[i];
      // Center of each cropped sprite should carry that pose's signature color.
      const cx = Math.floor(cell.width / 2);
      const cy = Math.floor(cell.height / 2);
      const o = (cy * cell.width + cx) * 4;
      assert.deepEqual([cell.rgba[o], cell.rgba[o + 1], cell.rgba[o + 2]], colors[i], `pose ${i} (${w}x${h})`);
    }
  }

  // Blank white image must fail cleanly.
  assert.throws(() => sliceSpriteSheet3x2(makeWhiteCanvas(180, 120), 180, 120), /empty_sheet_cell/);
});

test("removeWhiteHighRes removes outer white and optionally clears enclosed gaps without touching eye highlights", () => {
  const w = 160;
  const h = 160;
  const rgba = makeWhiteCanvas(w, h);
  // Character outer dark outline + yellow body
  fillRect(rgba, w, 24, 24, 112, 112, 50, 35, 25);
  fillRect(rgba, w, 30, 30, 100, 100, 250, 210, 40);
  // Tiny enclosed white eye highlight (3x3 = 9 px << threshold)
  fillRect(rgba, w, 50, 50, 10, 10, 40, 25, 20);
  fillRect(rgba, w, 53, 53, 3, 3, 255, 255, 255);
  // Medium enclosed white pocket like body-tail gap (14x14 = 196 px > 160*160*0.0012 = 31 px, < 18% fg)
  fillRect(rgba, w, 96, 86, 20, 20, 50, 35, 25);
  fillRect(rgba, w, 99, 89, 14, 14, 255, 255, 255);

  const cornerOff = 0;
  const eyeOff = (54 * w + 54) * 4;
  const gapOff = (95 * w + 105) * 4;

  const keepHoles = removeWhiteHighRes(rgba, w, h, { removeEnclosedHoles: false });
  assert.equal(keepHoles[cornerOff + 3], 0, "outer background cleared");
  assert.equal(keepHoles[eyeOff + 3], 255, "eye highlight preserved");
  assert.equal(keepHoles[gapOff + 3], 255, "enclosed gap preserved by default");

  const clearHoles = removeWhiteHighRes(rgba, w, h, { removeEnclosedHoles: true });
  assert.equal(clearHoles[cornerOff + 3], 0, "outer background cleared");
  assert.equal(clearHoles[eyeOff + 3], 255, "eye highlight still preserved");
  assert.equal(clearHoles[gapOff + 3], 0, "enclosed body-tail gap cleared when enabled");
});

test("compileActionSlots encodes 6-action MSPIX02 under 64 KB and passes Python validate_pack", () => {
  const { rgba } = makeSyntheticSheet(360, 240);
  const sliced = sliceSpriteSheet3x2(rgba, 360, 240);
  const slots = Object.fromEntries(sliced.cells.map((c) => [c.action, c]));

  const compiled = compileActionSlots({
    slots,
    edge: 64,
    maxColors: 48,
    dither: false,
    removeWhite: true,
    removeEnclosedHoles: false,
    uniformMaxSide: sliced.maxSide,
  });

  assert.equal(isMspixBytes(compiled.pack), true);
  assert.ok(compiled.pack.length <= MAX_PACK_BYTES, `size=${compiled.pack.length}`);
  assert.equal(compiled.decoded.format, "MSPIX02");
  assert.equal(compiled.decoded.width, 64);
  assert.deepEqual(
    compiled.decoded.actions.map((a) => a.name),
    ["idle", "listening", "thinking", "speaking", "happy", "tap"],
  );

  // Also test partial upload (only idle + speaking) and missing idle rejection.
  const partial = compileActionSlots({
    slots: { idle: slots.idle, speaking: slots.speaking },
    edge: 64,
    maxColors: 48,
  });
  assert.deepEqual(partial.decoded.actions.map((a) => a.name), ["idle", "speaking"]);
  assert.throws(() => compileActionSlots({ slots: { speaking: slots.speaking } }), /idle_action_required/);

  // Cross-validate against upstream Python validator.
  const pyManifest = validatePackWithPython(compiled.pack);
  assert.equal(pyManifest.format, "MSPIX02");
  assert.equal(pyManifest.width, 64);
  assert.equal(pyManifest.actions.length, 6);

  // Round-trip decode check.
  const redecoded = decodeMspix(compiled.pack);
  assert.equal(redecoded.actions.length, 6);

  // prepareFrameRgba cover mode fills corners for opaque image.
  const full = new Uint8ClampedArray(40 * 20 * 4);
  fillRect(full, 40, 0, 0, 40, 20, 40, 120, 200, 255);
  const covered = prepareFrameRgba({
    rgba: full,
    width: 40,
    height: 20,
    targetEdge: 32,
    fit: "cover",
    removeWhite: false,
  });
  assert.equal(covered[3], 255);
  assert.equal(isMspixBytes(new Uint8Array([1, 2, 3, 4])), false);
});
