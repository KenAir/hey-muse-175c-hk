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

import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import test from "node:test";
import { fileURLToPath } from "node:url";

import {
  ACTION_IDS,
  CAPABILITIES,
  MAX_PACK_BYTES,
  bindPack,
  crc32,
  decodeMspix,
  encodeMspix01,
  encodeMspix02,
  quantizeFrame,
  removeWhiteBackground,
  rgb888To565,
} from "../avatar-pack.js";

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
    } catch {
      // Try next candidate interpreter.
    }
  }
  throw new Error("No Python interpreter with Pillow/avatar_pixel found");
}

const PYTHON = findPythonWithAvatarPixel();

function validatePacksWithPython(packs) {
  const script = [
    "import base64, json, sys",
    "sys.path.insert(0, sys.argv[1])",
    "from avatar_pixel import AvatarError, validate_pack",
    "items = json.loads(sys.stdin.read())",
    "results = []",
    "for b64 in items:",
    "    raw = base64.b64decode(b64)",
    "    try:",
    "        results.append({'ok': True, 'manifest': validate_pack(raw)})",
    "    except AvatarError as exc:",
    "        results.append({'ok': False, 'error': exc.code})",
    "print(json.dumps(results))",
  ].join("\n");
  const payload = JSON.stringify(packs.map((p) => Buffer.from(p).toString("base64")));
  const stdout = execFileSync(PYTHON, ["-c", script, REPO_ROOT], {
    input: payload,
    encoding: "utf8",
    maxBuffer: 10 * 1024 * 1024,
  });
  return JSON.parse(stdout);
}

function makeSolidRgba(width, height, r, g, b, a = 255) {
  const rgba = new Uint8ClampedArray(width * height * 4);
  for (let i = 0; i < width * height; i++) {
    const o = i * 4;
    rgba[o] = r;
    rgba[o + 1] = g;
    rgba[o + 2] = b;
    rgba[o + 3] = a;
  }
  return rgba;
}

function makeGradientRgba(width, height) {
  const rgba = new Uint8ClampedArray(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const o = (y * width + x) * 4;
      rgba[o] = Math.round((x * 255) / (width - 1));
      rgba[o + 1] = Math.round((y * 255) / (height - 1));
      rgba[o + 2] = ((x + y) * 7) & 0xff;
      rgba[o + 3] = 255;
    }
  }
  return rgba;
}

function makeRingOnWhite(width, height) {
  const rgba = makeSolidRgba(width, height, 255, 255, 255, 255);
  const cx = width / 2;
  const cy = height / 2;
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const dx = x - cx + 0.5;
      const dy = y - cy + 0.5;
      const dist = Math.hypot(dx, dy);
      if (dist >= width * 0.2 && dist <= width * 0.35) {
        const o = (y * width + x) * 4;
        rgba[o] = 220;
        rgba[o + 1] = 48;
        rgba[o + 2] = 64;
        rgba[o + 3] = 255;
      }
    }
  }
  return rgba;
}

test("constants and IEEE crc32 match specification", () => {
  assert.equal(MAX_PACK_BYTES, 65536);
  assert.equal(CAPABILITIES, 15);
  assert.deepEqual(ACTION_IDS, {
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
  assert.equal(crc32(new TextEncoder().encode("123456789")), 0xcbf43926);
  assert.equal(crc32(new Uint8Array()), 0x00000000);
});

test("rgb888To565 matches avatar_pixel.compiler._rgb565", () => {
  assert.equal(rgb888To565(0, 0, 0), 0x0000);
  assert.equal(rgb888To565(255, 255, 255), 0xffff);
  assert.equal(rgb888To565(255, 0, 0), 0xf800);
  assert.equal(rgb888To565(0, 255, 0), 0x07e0);
  assert.equal(rgb888To565(0, 0, 255), 0x001f);
  assert.equal(rgb888To565(245, 130, 60), ((245 >> 3) << 11) | ((130 >> 2) << 5) | (60 >> 3));
});

test("removeWhiteBackground clears exterior white while preserving enclosed white", () => {
  const size = 32;
  const src = makeRingOnWhite(size, size);
  const srcCopy = new Uint8ClampedArray(src);
  const matted = removeWhiteBackground(src, size, size);

  // Input must not be mutated.
  assert.deepEqual(src, srcCopy);
  // Outer corners are removed.
  assert.equal(matted[3], 0);
  assert.equal(matted[(size - 1) * 4 + 3], 0);
  assert.equal(matted[(size * (size - 1)) * 4 + 3], 0);
  assert.equal(matted[(size * size - 1) * 4 + 3], 0);
  // Enclosed center white pixel stays fully opaque white.
  const center = (Math.floor(size / 2) * size + Math.floor(size / 2)) * 4;
  assert.equal(matted[center], 255);
  assert.equal(matted[center + 1], 255);
  assert.equal(matted[center + 2], 255);
  assert.equal(matted[center + 3], 255);

  // Non-white border is returned unchanged.
  const colored = makeSolidRgba(16, 16, 30, 80, 180, 255);
  assert.deepEqual(removeWhiteBackground(colored, 16, 16), colored);

  // Already transparent image is returned unchanged.
  const transparent = makeRingOnWhite(16, 16);
  transparent[3] = 120;
  assert.deepEqual(removeWhiteBackground(transparent, 16, 16), transparent);
});

test("quantizeFrame supports single-color exact palette and median-cut cap", () => {
  const solid = makeSolidRgba(16, 16, 120, 40, 200, 255);
  const q1 = quantizeFrame(solid, 16, 16, { maxColors: 24 });
  assert.equal(q1.palette.length, 1);
  assert.equal(q1.palette[0], rgb888To565(120, 40, 200));
  assert.ok(q1.indices.every((idx) => idx === 0));
  assert.ok(q1.alpha.every((a) => a === 255));

  const grad = makeGradientRgba(64, 64);
  const q2 = quantizeFrame(grad, 64, 64, { maxColors: 16, dither: true });
  assert.ok(q2.palette.length >= 1 && q2.palette.length <= 16);
  assert.equal(new Set(q2.palette).size, q2.palette.length);
  assert.ok(q2.indices.every((idx) => idx < q2.palette.length));
});

test("encodeMspix01 passes upstream Python validate_pack across sizes and options", () => {
  const packs = [
    encodeMspix01({ width: 64, height: 64, rgba: makeGradientRgba(64, 64), maxColors: 24 }),
    encodeMspix01({ width: 64, height: 64, rgba: makeGradientRgba(64, 64), maxColors: 24, dither: true }),
    encodeMspix01({
      width: 64,
      height: 64,
      rgba: makeRingOnWhite(64, 64),
      maxColors: 16,
      removeWhite: true,
    }),
    encodeMspix01({
      width: 96,
      height: 96,
      rgba: makeGradientRgba(96, 96),
      maxColors: 32,
      dither: false,
      sourceKey: "ab".repeat(32),
    }),
    encodeMspix01({
      width: 96,
      height: 96,
      rgba: makeRingOnWhite(96, 96),
      maxColors: 24,
      dither: true,
      removeWhite: true,
    }),
  ];

  // Include a deliberately corrupted pack to prove the Python verifier catches defects.
  const bad = new Uint8Array(packs[0]);
  bad[70] ^= 0xff;

  const results = validatePacksWithPython([...packs, bad]);
  assert.equal(results[0].ok, true);
  assert.equal(results[0].manifest.format, "MSPIX01");
  assert.equal(results[0].manifest.width, 64);
  assert.equal(results[0].manifest.source_key, "00".repeat(32));

  assert.equal(results[1].ok, true);
  assert.equal(results[1].manifest.format, "MSPIX01");

  assert.equal(results[2].ok, true);
  assert.equal(results[2].manifest.format, "MSPIX01");

  assert.equal(results[3].ok, true);
  assert.equal(results[3].manifest.width, 96);
  assert.equal(results[3].manifest.source_key, "ab".repeat(32));

  assert.equal(results[4].ok, true);
  assert.equal(results[4].manifest.width, 96);

  assert.equal(results[5].ok, false);
  assert.equal(results[5].error, "invalid_pack_crc");
});

test("encodeMspix02 sorts actions and bindPack rebinds source_key + header_crc", () => {
  const red = makeSolidRgba(32, 32, 240, 40, 40, 255);
  const blue = makeSolidRgba(32, 32, 40, 120, 240, 255);
  const green = makeSolidRgba(32, 32, 50, 220, 90, 255);

  const pack = encodeMspix02({
    width: 32,
    height: 32,
    maxColors: 8,
    actions: [
      { actionId: ACTION_IDS.tap, loop: false, frames: [{ rgba: green, durationMs: 240 }] },
      {
        actionId: ACTION_IDS.idle,
        loop: true,
        frames: [
          { rgba: red, durationMs: 500 },
          { rgba: blue, durationMs: 500 },
        ],
      },
    ],
  });

  const pairingKey = "0123456789abcdef".repeat(4);
  const bound = bindPack(pack, pairingKey);

  // Original pack remains unbound; bound pack has updated source_key and passes Python validation.
  assert.notDeepEqual(bound, pack);
  assert.deepEqual(bound.subarray(64), pack.subarray(64));

  const [unboundRes, boundRes] = validatePacksWithPython([pack, bound]);
  assert.equal(unboundRes.ok, true);
  assert.equal(unboundRes.manifest.format, "MSPIX02");
  assert.equal(unboundRes.manifest.source_key, "00".repeat(32));
  assert.deepEqual(
    unboundRes.manifest.actions.map((a) => a.name),
    ["idle", "tap"],
  );
  assert.equal(unboundRes.manifest.actions[0].loop, true);
  assert.equal(unboundRes.manifest.actions[1].loop, false);

  assert.equal(boundRes.ok, true);
  assert.equal(boundRes.manifest.source_key, pairingKey);
  assert.equal(boundRes.manifest.payload_crc32, unboundRes.manifest.payload_crc32);
  assert.notEqual(boundRes.manifest.header_crc32, unboundRes.manifest.header_crc32);
});

test("rejects blank images, oversized packs, and invalid bind keys", () => {
  const blank = makeSolidRgba(32, 32, 0, 0, 0, 0);
  assert.throws(() => encodeMspix01({ width: 32, height: 32, rgba: blank }), /blank_image/);

  // 16 frames of 64x64 exceeds 65,536 bytes (16 * ~8,204 > 65,536).
  const frame64 = makeSolidRgba(64, 64, 100, 150, 200, 255);
  assert.throws(
    () =>
      encodeMspix02({
        width: 64,
        height: 64,
        actions: [
          {
            actionId: ACTION_IDS.idle,
            loop: true,
            frames: Array.from({ length: 16 }, () => ({ rgba: frame64, durationMs: 100 })),
          },
        ],
      }),
    /pack_bytes_exceeded/,
  );

  const valid = encodeMspix01({ width: 16, height: 16, rgba: makeSolidRgba(16, 16, 1, 2, 3, 255) });
  assert.throws(() => bindPack(valid, "not-hex"), /invalid_source_key/);
  assert.throws(() => bindPack(valid, "ab".repeat(31)), /invalid_source_key/);
  assert.throws(() => bindPack(new Uint8Array(32), "ab".repeat(32)), /invalid_pack_size/);
});

test("decodeMspix round-trips MSPIX01 and MSPIX02 and rejects corrupted packs", () => {
  // Round-trip MSPIX01 with transparent + opaque pixels.
  const ring = makeRingOnWhite(32, 32);
  const pack1 = encodeMspix01({
    width: 32,
    height: 32,
    rgba: ring,
    maxColors: 16,
    removeWhite: true,
    sourceKey: "12".repeat(32),
  });
  const dec1 = decodeMspix(pack1);
  assert.equal(dec1.format, "MSPIX01");
  assert.equal(dec1.width, 32);
  assert.equal(dec1.height, 32);
  assert.equal(dec1.byteLength, pack1.length);
  assert.equal(dec1.sourceKeyHex, "12".repeat(32));
  assert.equal(dec1.actions.length, 1);
  assert.equal(dec1.actions[0].name, "idle");
  assert.equal(dec1.actions[0].frames.length, 1);
  assert.equal(dec1.actions[0].frames[0].rgba.length, 32 * 32 * 4);
  // Corner must remain transparent and ring pixel opaque reddish.
  assert.equal(dec1.actions[0].frames[0].rgba[3], 0);
  const ringIdx = (16 * 32 + 7) * 4;
  assert.equal(dec1.actions[0].frames[0].rgba[ringIdx + 3], 255);
  assert.ok(dec1.actions[0].frames[0].rgba[ringIdx] > 200);

  // Round-trip MSPIX02 multi-action pack.
  const red = makeSolidRgba(24, 24, 240, 32, 32, 255);
  const green = makeSolidRgba(24, 24, 32, 220, 64, 255);
  const blue = makeSolidRgba(24, 24, 32, 96, 240, 255);
  const pack2 = encodeMspix02({
    width: 24,
    height: 24,
    maxColors: 16,
    actions: [
      { actionId: ACTION_IDS.idle, loop: true, frames: [{ rgba: red, durationMs: 300 }, { rgba: blue, durationMs: 250 }] },
      { actionId: ACTION_IDS.happy, loop: false, frames: [{ rgba: green, durationMs: 400 }] },
    ],
  });
  const dec2 = decodeMspix(pack2);
  assert.equal(dec2.format, "MSPIX02");
  assert.equal(dec2.width, 24);
  assert.equal(dec2.height, 24);
  assert.deepEqual(dec2.actions.map((a) => a.name), ["idle", "happy"]);
  assert.equal(dec2.actions[0].loop, true);
  assert.equal(dec2.actions[0].frames.length, 2);
  assert.equal(dec2.actions[0].frames[0].durationMs, 300);
  assert.equal(dec2.actions[0].frames[1].durationMs, 250);
  assert.equal(dec2.actions[1].loop, false);
  assert.ok(dec2.actions[1].frames[0].rgba[1] > 200);

  // Corruption checks.
  assert.throws(() => decodeMspix(new Uint8Array(10)), /invalid_pack_size/);
  const badMagic = new Uint8Array(pack1);
  badMagic[0] = 0x58;
  assert.throws(() => decodeMspix(badMagic), /invalid_pack_header/);

  const badHeaderCrc = new Uint8Array(pack1);
  badHeaderCrc[60] ^= 0x01;
  assert.throws(() => decodeMspix(badHeaderCrc), /invalid_pack_crc/);

  const badPayloadCrc = new Uint8Array(pack1);
  badPayloadCrc[badPayloadCrc.length - 1] ^= 0xff;
  assert.throws(() => decodeMspix(badPayloadCrc), /invalid_pack_crc/);

  const badFrameCrc = new Uint8Array(pack2);
  // Flip a byte inside first frame payload and recompute payload_crc so frame_crc fails specifically.
  badFrameCrc[badFrameCrc.length - 1] ^= 0x01;
  const v = new DataView(badFrameCrc.buffer);
  v.setUint32(56, crc32(badFrameCrc.subarray(64)), true);
  v.setUint32(60, crc32(badFrameCrc.subarray(0, 60)), true);
  assert.throws(() => decodeMspix(badFrameCrc), /invalid_frame_crc/);

  // Trailing garbage byte must be rejected.
  const trailing = new Uint8Array(pack1.length + 1);
  trailing.set(pack1);
  assert.throws(() => decodeMspix(trailing), /invalid_pack_size/);
});
