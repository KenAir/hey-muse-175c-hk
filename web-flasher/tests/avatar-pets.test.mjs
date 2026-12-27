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

import { MAX_PACK_BYTES } from "../avatar-pack.js";
import {
  HATS,
  PALETTES,
  PETS,
  PET_SIZE,
  PREVIEW_ACTIONS,
  WEARS,
  compilePetPack,
  renderPetActions,
} from "../avatar-pets.js";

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
    maxBuffer: 20 * 1024 * 1024,
  });
  return JSON.parse(stdout);
}

test("exports expected pet catalog constants", () => {
  assert.equal(PET_SIZE, 48);
  assert.deepEqual(PETS, ["cat", "panda", "shiba", "red_panda", "astronaut"]);
  assert.deepEqual(HATS, ["none", "bucket", "crown", "catears", "santa"]);
  assert.deepEqual(WEARS, ["none", "shades", "glasses", "bowtie", "scarf"]);
  assert.deepEqual(PALETTES, ["classic", "sakura", "mint", "cyber"]);
  assert.deepEqual(PREVIEW_ACTIONS, ["idle", "listening", "thinking", "speaking", "tap"]);
});

test("all 5 base pets compile to valid MSPIX02 packs under 65,536 bytes", () => {
  const compiled = PETS.map((pet) => ({ pet, ...compilePetPack({ pet }) }));
  const results = validatePacksWithPython(compiled.map((entry) => entry.pack));

  for (let i = 0; i < compiled.length; i++) {
    const { pet, pack, actions } = compiled[i];
    const res = results[i];
    assert.equal(res.ok, true, `${pet} failed validate_pack: ${res.error}`);
    const m = res.manifest;
    assert.equal(m.format, "MSPIX02", pet);
    assert.equal(m.width, 48, pet);
    assert.equal(m.height, 48, pet);
    assert.ok(m.total_size <= MAX_PACK_BYTES, `${pet} exceeded 65,536 bytes: ${m.total_size}`);
    assert.equal(m.total_size, pack.length, pet);
    assert.equal(m.total_frames, 12, pet);
    assert.deepEqual(
      m.actions.map((a) => a.name),
      ["idle", "listening", "thinking", "speaking", "tap"],
      pet,
    );
    const byName = Object.fromEntries(m.actions.map((a) => [a.name, a]));
    assert.equal(byName.idle.loop, true, `${pet} idle must loop`);
    assert.equal(byName.tap.loop, false, `${pet} tap must not loop`);
    assert.equal(actions.length, 5, pet);
    // Transparent canvas margins ensure the sprite is actually masked cleanly.
    const idleRgba = actions[0].frames[0].rgba;
    assert.equal(idleRgba[3], 0, `${pet} top-left corner should be transparent`);
  }
});

test("combinations covering all 5 hats, 5 wears, and 4 palettes pass validate_pack", () => {
  const combos = [];
  for (let i = 0; i < Math.max(PETS.length, HATS.length, WEARS.length, PALETTES.length); i++) {
    combos.push({
      pet: PETS[i % PETS.length],
      hat: HATS[i % HATS.length],
      wear: WEARS[i % WEARS.length],
      palette: PALETTES[i % PALETTES.length],
    });
  }
  // Extra heavy-color combinations to confirm the 24-color cap keeps sizes bounded.
  combos.push(
    { pet: "red_panda", hat: "santa", wear: "scarf", palette: "cyber" },
    { pet: "astronaut", hat: "crown", wear: "shades", palette: "sakura" },
    { pet: "panda", hat: "catears", wear: "bowtie", palette: "mint" },
    { pet: "shiba", hat: "bucket", wear: "glasses", palette: "classic" },
  );

  const packs = combos.map((combo) => compilePetPack(combo).pack);
  const results = validatePacksWithPython(packs);

  for (let i = 0; i < combos.length; i++) {
    const label = JSON.stringify(combos[i]);
    assert.equal(results[i].ok, true, `${label} failed: ${results[i].error}`);
    assert.equal(results[i].manifest.format, "MSPIX02", label);
    assert.ok(results[i].manifest.total_size <= MAX_PACK_BYTES, label);
    assert.equal(results[i].manifest.width, 48, label);
    assert.equal(results[i].manifest.height, 48, label);
    assert.deepEqual(
      results[i].manifest.actions.map((a) => a.name),
      ["idle", "listening", "thinking", "speaking", "tap"],
      label,
    );
  }
});

test("renderPetActions rejects unknown customization options", () => {
  assert.throws(() => renderPetActions({ pet: "dragon" }), /unknown_pet/);
  assert.throws(() => renderPetActions({ hat: "helmet" }), /unknown_hat/);
  assert.throws(() => renderPetActions({ wear: "cape" }), /unknown_wear/);
  assert.throws(() => renderPetActions({ palette: "neon" }), /unknown_palette/);
});
