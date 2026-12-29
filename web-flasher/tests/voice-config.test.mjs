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
import { copyFile, mkdtemp, readdir, readFile, rm } from "node:fs/promises";
import { tmpdir } from "node:os";
import path from "node:path";
import test from "node:test";
import { fileURLToPath } from "node:url";

const dir = fileURLToPath(new URL("../", import.meta.url));
const { readGadgetVersion } = await import("../version-read.js");
const {
  AZURE_DEFAULT_REGION,
  AZURE_REGIONS,
  AZURE_VOICES,
  EDGE_DEFAULT_VOICE,
  EDGE_VOICES,
  GEMINI_TTS_DEFAULT_MODEL,
  GEMINI_TTS_DEFAULT_VOICE,
  GEMINI_TTS_MODELS,
  GEMINI_TTS_VOICES,
  HK_KEY_MAX,
  LOCAL_STT_DEFAULT_MODEL,
  LOCAL_STT_PRESETS,
  LOCAL_TTS_PRESETS,
  MINIMAX_DEFAULT_MODEL,
  MINIMAX_MODELS,
  MINIMAX_VOICES,
  RELAY_DEFAULT_MODEL,
  STT_MODELS,
  TTS_DEFAULT_TONE,
  TTS_PITCH_DEFAULT,
  TTS_SPEED_DEFAULT,
  TTS_TONES,
  VoiceConfigSession,
  buildVoiceCommands,
  detectUiTtsMode,
  formatTtsPitch,
  formatTtsSpeed,
  isTtsKeyMissing,
  maskLogLine,
  parseCommandReply,
  parseVoiceStatus,
  validateKeySafe,
  validateRelayUrl,
  validateTokenSafe,
  validateTtsPitch,
  validateTtsSpeed,
  validateTtsTone,
} = await import("../voice-config.js");

class FakeVoicePort {
  constructor({ onCommand } = {}) {
    this.commands = [];
    this.pending = "";
    this.closed = false;
    this.onCommand = onCommand;
    this.state = {
      ui_lang: "zh_hk",
      stt: "gemini",
      stt_key_set: false,
      stt_model: "gemini-2.5-flash-lite",
      stt_url: "",
      tts: "gemini",
      tts_key_set: false,
      tts_model: GEMINI_TTS_DEFAULT_MODEL,
      tts_voice: GEMINI_TTS_DEFAULT_VOICE,
      tts_region: "eastasia",
      tts_url: "",
      tts_speed: TTS_SPEED_DEFAULT,
      tts_pitch: TTS_PITCH_DEFAULT,
      tts_tone: TTS_DEFAULT_TONE,
      hint: true,
    };
    this._readable = new ReadableStream({ start: (c) => { this.controller = c; } });
    this._writable = new WritableStream({
      write: (bytes) => {
        this.pending += new TextDecoder().decode(bytes);
        let nl;
        while ((nl = this.pending.indexOf("\n")) >= 0) {
          const line = this.pending.slice(0, nl).trim();
          this.pending = this.pending.slice(nl + 1);
          if (line) this.handle(line);
        }
      },
    });
  }
  get readable() { return this._readable; }
  get writable() { return this._writable; }
  async open(options) { this.options = options; }
  async setSignals(signals) { this.signals = signals; }
  async close() {
    if (this._readable.locked || this._writable.locked) throw new TypeError("locked stream");
    this.closed = true;
  }
  emit(text) {
    // Emit in tiny chunks to exercise streaming line assembly.
    const bytes = new TextEncoder().encode(text);
    for (let i = 0; i < bytes.length; i += 3) {
      this.controller.enqueue(bytes.slice(i, i + 3));
    }
  }
  handle(line) {
    this.commands.push(line);
    if (this.onCommand && this.onCommand(line, this) === true) return;
    if (line === ">voice.status") {
      this.emit(`@voice ${JSON.stringify(this.state)}\r\n`);
      this.emit("I (10) muse_ble: cmd voice.status= -> ok\r\n");
      return;
    }
    if (line === ">voice.test") {
      this.emit("I (11) muse_ble: cmd voice.test= -> ok\r\n");
      return;
    }
    if (!line.startsWith(">")) return;
    const eq = line.indexOf("=");
    const cmd = eq >= 0 ? line.slice(1, eq) : line.slice(1);
    const val = eq >= 0 ? line.slice(eq + 1) : "";
    if (cmd === "voice.stt_key") {
      this.state.stt_key_set = val.length > 0;
      this.emit("I (12) muse_ble: cmd voice.stt_key -> ok\r\n");
      return;
    }
    if (cmd === "voice.tts_key") {
      this.state.tts_key_set = val.length > 0;
      this.emit("I (13) muse_ble: cmd voice.tts_key -> ok\r\n");
      return;
    }
    if (cmd === "ui_lang") this.state.ui_lang = val;
    else if (cmd === "voice.stt") this.state.stt = val;
    else if (cmd === "voice.stt_model") this.state.stt_model = val;
    else if (cmd === "voice.tts") this.state.tts = val;
    else if (cmd === "voice.tts_model") this.state.tts_model = val;
    else if (cmd === "voice.tts_voice") this.state.tts_voice = val;
    else if (cmd === "voice.tts_region") this.state.tts_region = val;
    else if (cmd === "voice.tts_url") this.state.tts_url = val;
    else if (cmd === "voice.tts_speed") this.state.tts_speed = Number(val);
    else if (cmd === "voice.tts_pitch") this.state.tts_pitch = Number(val);
    else if (cmd === "voice.tts_tone") this.state.tts_tone = val;
    else if (cmd === "voice.hint") this.state.hint = val === "1";
    this.emit(`I (14) muse_ble: cmd ${cmd}=${val} -> ok\r\n`);
  }
}

test("parseVoiceStatus parses minimal and full @voice lines and ignores other lines", () => {
  assert.equal(parseVoiceStatus("I (10) muse_ble: unrelated log"), null);
  const minimal = parseVoiceStatus(
    '@voice {"ui_lang":"zh_hk","stt":"gemini","stt_key_set":true,"tts":"gemini","tts_key_set":false}',
  );
  assert.deepEqual(minimal, {
    ui_lang: "zh_hk",
    stt: "gemini",
    stt_key_set: true,
    stt_model: "gemini-2.5-flash-lite",
    stt_url: "",
    tts: "gemini",
    tts_key_set: false,
    tts_model: "",
    tts_voice: "",
    tts_region: "eastasia",
    tts_url: "",
    tts_speed: 100,
    tts_pitch: 0,
    tts_tone: "neutral",
    hint: true,
  });

  const localStt = parseVoiceStatus(
    '@voice {"ui_lang":"zh_hk","stt":"local","stt_key_set":false,"stt_model":"whisper-1",'
    + '"stt_url":"http://192.168.1.100:8080/v1/chat/completions","tts":"relay","tts_key_set":false,'
    + '"tts_url":"http://192.168.1.100:8080/v1/audio/speech"}',
  );
  assert.equal(localStt.stt, "local");
  assert.equal(localStt.stt_url, "http://192.168.1.100:8080/v1/chat/completions");
  assert.equal(detectUiTtsMode(localStt), "local_ai");

  const full = parseVoiceStatus(
    '\x1b[0;32m@voice {"ui_lang":"en","stt":"muse","stt_key_set":false,"stt_model":"gemini-2.5-flash",'
    + '"tts":"azure","tts_key_set":true,"tts_model":"","tts_voice":"zh-HK-HiuMaanNeural",'
    + '"tts_region":"eastasia","tts_url":"","tts_speed":115,"tts_pitch":-5,"tts_tone":"gentle","hint":false}\x1b[0m',
  );
  assert.equal(full.ui_lang, "en");
  assert.equal(full.stt, "muse");
  assert.equal(full.stt_model, "gemini-2.5-flash");
  assert.equal(full.tts, "azure");
  assert.equal(full.tts_key_set, true);
  assert.equal(full.tts_voice, "zh-HK-HiuMaanNeural");
  assert.equal(full.tts_speed, 115);
  assert.equal(full.tts_pitch, -5);
  assert.equal(full.tts_tone, "gentle");
  assert.equal(full.hint, false);

  const clampedFallback = parseVoiceStatus(
    '@voice {"ui_lang":"zh_hk","stt":"muse","stt_key_set":false,"tts":"gemini","tts_key_set":true,'
    + '"tts_speed":999,"tts_pitch":-99,"tts_tone":"angry"}',
  );
  assert.equal(clampedFallback.tts_speed, 100);
  assert.equal(clampedFallback.tts_pitch, 0);
  assert.equal(clampedFallback.tts_tone, "neutral");

  assert.throws(() => parseVoiceStatus("@voice {broken"));
  assert.throws(() => parseVoiceStatus('@voice {"error":"oom"}'));
  assert.throws(() => parseVoiceStatus('@voice {"ui_lang":"fr","stt":"gemini","stt_key_set":true,"tts":"gemini","tts_key_set":false}'));
  assert.throws(() => parseVoiceStatus('@voice {"ui_lang":"zh_hk","stt":"whisper","stt_key_set":true,"tts":"gemini","tts_key_set":false}'));
  assert.throws(() => parseVoiceStatus('@voice {"ui_lang":"zh_hk","stt":"gemini","stt_key_set":true,"tts":"fish","tts_key_set":false}'));
  assert.throws(() => parseVoiceStatus('@voice {"ui_lang":"zh_hk","stt":"gemini","stt_key_set":true,"tts":"polly","tts_key_set":false}'));

  const minimax = parseVoiceStatus(
    '@voice {"ui_lang":"zh_hk","stt":"muse","stt_key_set":false,"tts":"minimax","tts_key_set":true,'
    + '"tts_model":"speech-2.8-turbo","tts_voice":"Cantonese_ProfessionalHost（F)","tts_speed":105,"tts_pitch":-4,"tts_tone":"gentle"}',
  );
  assert.equal(minimax.tts, "minimax");
  assert.equal(minimax.tts_key_set, true);
  assert.equal(minimax.tts_model, "speech-2.8-turbo");
  assert.equal(minimax.tts_voice, "Cantonese_ProfessionalHost（F)");
  assert.equal(minimax.tts_pitch, -4);
  assert.equal(minimax.tts_tone, "gentle");
});

test("buildVoiceCommands emits mode-scoped ordered lines and preserves saved fields", () => {
  // gemini TTS: emits tts_model, tts_voice, tts_speed & tts_tone; omits tts_region, tts_url & tts_pitch; ignores invalid hidden values.
  assert.deepEqual(
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "gemini",
      sttKey: "",
      sttModel: "gemini-2.5-flash-lite",
      tts: "gemini",
      ttsKey: "",
      ttsModel: GEMINI_TTS_DEFAULT_MODEL,
      ttsVoice: "Aoede",
      ttsRegion: "INVALID_REGION",
      ttsUrl: "http://example.com/blocked",
      ttsSpeed: 110,
      ttsTone: "cheerful",
      hint: true,
    }),
    [
      ">ui_lang=zh_hk",
      ">voice.stt=gemini",
      ">voice.stt_model=gemini-2.5-flash-lite",
      ">voice.tts=gemini",
      ">voice.tts_model=gemini-2.5-flash-preview-tts",
      ">voice.tts_voice=Aoede",
      ">voice.tts_speed=110",
      ">voice.tts_tone=cheerful",
      ">voice.hint=1",
    ],
  );

  // local AI STT + local AI TTS: emits >voice.stt=local, >voice.stt_url, and maps local_ai TTS to >voice.tts=relay.
  assert.deepEqual(
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "local",
      sttKey: "",
      sttModel: LOCAL_STT_DEFAULT_MODEL,
      sttUrl: LOCAL_STT_PRESETS.strata.url,
      tts: "local_ai",
      ttsKey: "",
      ttsModel: LOCAL_TTS_PRESETS.strata.model,
      ttsVoice: LOCAL_TTS_PRESETS.strata.voice,
      ttsUrl: LOCAL_TTS_PRESETS.strata.url,
      ttsSpeed: 100,
      hint: true,
    }),
    [
      ">ui_lang=zh_hk",
      ">voice.stt=local",
      ">voice.stt_model=whisper-1",
      ">voice.stt_url=http://192.168.1.100:8080/v1/chat/completions",
      ">voice.tts=relay",
      ">voice.tts_model=tts-1",
      ">voice.tts_voice=zh-HK-HiuGaaiNeural",
      ">voice.tts_url=http://192.168.1.100:8080/v1/audio/speech",
      ">voice.tts_speed=100",
      ">voice.hint=1",
    ],
  );
  assert.throws(() =>
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "local",
      sttUrl: "http://evil.com/v1/audio/transcriptions",
      tts: "off",
    }),
  );
  assert.throws(() =>
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "local",
      sttUrl: "",
      tts: "off",
    }),
  );

  // azure: emits tts_voice, tts_region, tts_speed & tts_pitch; omits tts_model, tts_url & tts_tone.
  assert.deepEqual(
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "gemini",
      sttModel: "gemini-2.5-flash-lite",
      tts: "azure",
      ttsKey: "azure_secret_99",
      ttsModel: "ignored-model",
      ttsVoice: "zh-HK-HiuMaanNeural",
      ttsRegion: AZURE_DEFAULT_REGION,
      ttsUrl: "http://example.com/ignored",
      ttsSpeed: 95,
      ttsPitch: -5,
      hint: true,
    }),
    [
      ">ui_lang=zh_hk",
      ">voice.stt=gemini",
      ">voice.stt_model=gemini-2.5-flash-lite",
      ">voice.tts=azure",
      ">voice.tts_key=azure_secret_99",
      ">voice.tts_voice=zh-HK-HiuMaanNeural",
      ">voice.tts_region=eastasia",
      ">voice.tts_speed=95",
      ">voice.tts_pitch=-5",
      ">voice.hint=1",
    ],
  );

  // relay: emits tts_model, tts_voice, tts_url & tts_speed; omits tts_region, tts_pitch & tts_tone unless explicitly given.
  assert.deepEqual(
    buildVoiceCommands({
      uiLang: "en",
      stt: "gemini",
      sttKey: "AIzaSyTestKey1234",
      sttModel: "gemini-2.5-flash",
      tts: "relay",
      ttsKey: "relay_secret_5678",
      ttsModel: RELAY_DEFAULT_MODEL,
      ttsVoice: "alloy",
      ttsRegion: "INVALID_HIDDEN",
      ttsUrl: "https://my-worker.workers.dev/tts",
      hint: false,
    }),
    [
      ">ui_lang=en",
      ">voice.stt=gemini",
      ">voice.stt_key=AIzaSyTestKey1234",
      ">voice.stt_model=gemini-2.5-flash",
      ">voice.tts=relay",
      ">voice.tts_key=relay_secret_5678",
      ">voice.tts_model=tts-1",
      ">voice.tts_voice=alloy",
      ">voice.tts_url=https://my-worker.workers.dev/tts",
      ">voice.tts_speed=100",
      ">voice.hint=0",
    ],
  );

  // Explicit cross-provider style overrides are validated and emitted.
  assert.deepEqual(
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "muse",
      tts: "gemini",
      ttsModel: GEMINI_TTS_DEFAULT_MODEL,
      ttsVoice: "Zephyr",
      ttsSpeed: 120,
      ttsPitch: 5,
      ttsTone: "excited",
      hint: true,
    }),
    [
      ">ui_lang=zh_hk",
      ">voice.stt=muse",
      ">voice.stt_model=gemini-2.5-flash-lite",
      ">voice.tts=gemini",
      ">voice.tts_model=gemini-2.5-flash-preview-tts",
      ">voice.tts_voice=Zephyr",
      ">voice.tts_speed=120",
      ">voice.tts_pitch=5",
      ">voice.tts_tone=excited",
      ">voice.hint=1",
    ],
  );

  // off: emits ONLY >voice.tts=off (preserves saved TTS key/model/voice/region/url/style on device).
  assert.deepEqual(
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "muse",
      sttKey: "ignored-when-clearing",
      clearSttKey: true,
      sttModel: STT_MODELS[0],
      tts: "off",
      ttsKey: "ignored-when-off",
      clearTtsKey: true,
      ttsModel: "ignored",
      ttsVoice: "ignored",
      ttsRegion: "INVALID_REGION",
      ttsUrl: "http://example.com/ignored",
      ttsSpeed: 999,
      ttsPitch: -99,
      ttsTone: "invalid",
      hint: true,
    }),
    [
      ">ui_lang=zh_hk",
      ">voice.stt=muse",
      ">voice.stt_key=",
      ">voice.stt_model=gemini-2.5-flash-lite",
      ">voice.tts=off",
      ">voice.hint=1",
    ],
  );

  assert.equal(validateKeySafe("part1 part2"), false);
  assert.equal(validateKeySafe("AIzaSyValid_Key-123"), true);
  assert.equal(validateTtsSpeed(70), true);
  assert.equal(validateTtsSpeed(140), true);
  assert.equal(validateTtsSpeed("105"), true);
  assert.equal(validateTtsSpeed(69), false);
  assert.equal(validateTtsSpeed(141), false);
  assert.equal(validateTtsSpeed(100.5), false);
  assert.equal(validateTtsSpeed("fast"), false);
  assert.equal(validateTtsPitch(-15), true);
  assert.equal(validateTtsPitch(0), true);
  assert.equal(validateTtsPitch(15), true);
  assert.equal(validateTtsPitch("+5"), true);
  assert.equal(validateTtsPitch(-16), false);
  assert.equal(validateTtsPitch(16), false);
  assert.equal(validateTtsPitch(1.5), false);
  for (const tone of TTS_TONES) assert.equal(validateTtsTone(tone), true);
  assert.equal(validateTtsTone("angry"), false);
  assert.equal(formatTtsSpeed(100), "100% (1.00x)");
  assert.equal(formatTtsSpeed(115), "115% (1.15x)");
  assert.equal(formatTtsPitch(0), "0%");
  assert.equal(formatTtsPitch(5), "+5%");
  assert.equal(formatTtsPitch(-5), "-5%");

  // minimax: emits model, UTF-8 Cantonese voice ID, 350-char key, speed, pitch & tone.
  const longKey350 = `sk-api-${"A".repeat(343)}`;
  assert.equal(HK_KEY_MAX, 512);
  assert.equal(longKey350.length, 350);
  assert.deepEqual(
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "muse",
      tts: "minimax",
      ttsKey: longKey350,
      ttsModel: MINIMAX_DEFAULT_MODEL,
      ttsVoice: "Cantonese_ProfessionalHost（F)",
      ttsSpeed: 105,
      ttsPitch: -3,
      ttsTone: "cheerful",
      hint: true,
    }),
    [
      ">ui_lang=zh_hk",
      ">voice.stt=muse",
      ">voice.stt_model=gemini-2.5-flash-lite",
      ">voice.tts=minimax",
      `>voice.tts_key=${longKey350}`,
      ">voice.tts_model=speech-2.8-turbo",
      ">voice.tts_voice=Cantonese_ProfessionalHost（F)",
      ">voice.tts_speed=105",
      ">voice.tts_pitch=-3",
      ">voice.tts_tone=cheerful",
      ">voice.hint=1",
    ],
  );
  assert.equal(validateKeySafe(longKey350), true);
  assert.equal(validateKeySafe("k".repeat(512)), true);
  assert.equal(validateKeySafe("k".repeat(513)), false);
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "muse", tts: "minimax", ttsKey: "k".repeat(513) }));
  assert.equal(validateTokenSafe("Cantonese_ProfessionalHost（M)", 96), true);
  assert.equal(validateTokenSafe("你".repeat(33), 96), false); // 99 UTF-8 bytes > 96
  assert.equal(MINIMAX_MODELS.length, 4);
  assert.equal(MINIMAX_VOICES.length, 6);
  assert.equal(EDGE_VOICES.length, 3);
  assert.equal(GEMINI_TTS_MODELS.length, 2);
  assert.equal(GEMINI_TTS_VOICES.length, 8);
  assert.equal(AZURE_REGIONS.length, 4);

  // edge_cf: maps to firmware relay + tts-1 + validated Worker URL + optional key + speed.
  assert.deepEqual(
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "muse",
      tts: "edge_cf",
      ttsKey: "",
      ttsVoice: EDGE_DEFAULT_VOICE,
      ttsUrl: "https://my-edge.example.workers.dev/v1/audio/speech",
      ttsSpeed: 110,
      hint: true,
    }),
    [
      ">ui_lang=zh_hk",
      ">voice.stt=muse",
      ">voice.stt_model=gemini-2.5-flash-lite",
      ">voice.tts=relay",
      ">voice.tts_model=tts-1",
      ">voice.tts_voice=zh-HK-HiuGaaiNeural",
      ">voice.tts_url=https://my-edge.example.workers.dev/v1/audio/speech",
      ">voice.tts_speed=110",
      ">voice.hint=1",
    ],
  );
  assert.throws(() =>
    buildVoiceCommands({
      uiLang: "zh_hk",
      stt: "muse",
      tts: "edge_cf",
      ttsVoice: EDGE_DEFAULT_VOICE,
      ttsUrl: "http://example.com/v1/audio/speech",
    }),
  );

  // detectUiTtsMode restores edge_cf for Cloudflare workers.dev URLs or Edge HK voices.
  assert.equal(detectUiTtsMode({ tts: "relay", tts_voice: "zh-HK-HiuGaaiNeural", tts_url: "" }), "edge_cf");
  assert.equal(
    detectUiTtsMode({ tts: "relay", tts_voice: "custom", tts_url: "https://abc.workers.dev/v1/audio/speech" }),
    "edge_cf",
  );
  assert.equal(
    detectUiTtsMode({ tts: "relay", tts_voice: "alloy", tts_url: "https://tts.example.com/v1/audio/speech" }),
    "relay",
  );
  assert.equal(detectUiTtsMode({ tts: "minimax", tts_voice: "Cantonese_CuteGirl", tts_url: "" }), "minimax");

  assert.equal(isTtsKeyMissing({ tts: "minimax", tts_key_set: false }), true);
  assert.equal(isTtsKeyMissing({ tts: "minimax", tts_key_set: true }), false);
  assert.equal(isTtsKeyMissing({ tts: "gemini", tts_key_set: false }), true);
  assert.equal(isTtsKeyMissing({ tts: "azure", tts_key_set: false }), true);
  assert.equal(isTtsKeyMissing({ tts: "gemini", tts_key_set: true }), false);
  assert.equal(isTtsKeyMissing({ tts: "relay", tts_key_set: false }), false);
  assert.equal(isTtsKeyMissing({ tts: "off", tts_key_set: false }), false);

  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", sttKey: "part1 part2", tts: "off" }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "fish" }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "gemini", ttsKey: "part1 part2" }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "gemini", ttsSpeed: 65 }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "gemini", ttsSpeed: 145 }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "gemini", ttsTone: "angry" }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "azure", ttsPitch: -16 }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "azure", ttsPitch: 16 }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "relay", ttsUrl: "http://example.com/tts" }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", tts: "azure", ttsRegion: "EastAsia" }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", sttKey: "bad\nkey", tts: "off" }));
  assert.throws(() => buildVoiceCommands({ uiLang: "zh_hk", stt: "gemini", sttModel: "", tts: "off" }));
  assert.ok(AZURE_VOICES.some((v) => v.id === "zh-HK-HiuMaanNeural"));
  assert.ok(AZURE_VOICES.some((v) => v.id === "zh-HK-HiuGaaiNeural"));
  assert.ok(AZURE_VOICES.some((v) => v.id === "zh-HK-WanLungNeural"));
});

test("validateRelayUrl enforces HTTPS or private RFC1918/loopback IPv4 HTTP", () => {
  for (const ok of [
    "",
    "https://my-worker.workers.dev/tts",
    "https://tts.example.com:8443/v1/audio/speech",
    "https://[::1]:8443/tts",
    "http://192.168.1.20:8000/tts",
    "http://10.0.0.5/tts",
    "http://172.16.0.1:9000/tts",
    "http://172.31.255.254/tts",
    "http://127.0.0.1:8080/tts",
  ]) {
    assert.equal(validateRelayUrl(ok), true, `expected allow: ${ok}`);
  }
  for (const bad of [
    "http://example.com/tts",
    "http://127.0.0.2/tts",
    "http://172.15.255.254/tts",
    "http://172.32.0.1/tts",
    "http://192.169.1.1/tts",
    "http://user@192.168.1.20/tts",
    "http://192.168.1.20.evil.com/tts",
    "http://192.168.01.20/tts",
    "http://192.168.1.20:0/tts",
    "http://192.168.1.20:70000/tts",
    "https://",
    "https://user:pass@example.com/tts",
    "https://example.com\\@evil.com/tts",
    "ftp://example.com/tts",
    "https://example.com/has space",
    `https://example.com/${"a".repeat(190)}`,
  ]) {
    assert.equal(validateRelayUrl(bad), false, `expected reject: ${bad}`);
  }
});

test("maskLogLine redacts voice keys in console lines and JSON", () => {
  const fish = "fish_super_secret_12345";
  const gemini = "AIzaSyGeminiSecret_98765";
  const token = "mgst_FAKEfakeFAKEfake0123456789abcdef";
  const samples = [
    `>voice.tts_key=${fish}`,
    `>voice.stt_key=${gemini}`,
    `sending voice.tts_key=${fish} to gadget`,
    JSON.stringify({ stt_key: gemini, tts_key: fish, sdk_token: token }),
    `>sdk_token=${token}`,
  ];
  for (const s of samples) {
    const masked = maskLogLine(s);
    assert.ok(!masked.includes(fish), masked);
    assert.ok(!masked.includes(gemini), masked);
    assert.ok(!masked.includes(token), masked);
  }
  assert.match(maskLogLine(`>voice.tts_key=${fish}`), /^>voice\.tts_key=<redacted: \d+ chars, sha256 [0-9a-f]{8}>$/);
  const spaced = maskLogLine(">voice.tts_key=part1 part2");
  assert.ok(!spaced.includes("part1"), spaced);
  assert.ok(!spaced.includes("part2"), spaced);
  assert.match(spaced, /^>voice\.tts_key=<redacted: 11 chars, sha256 [0-9a-f]{8}>$/);
  const spacedStt = maskLogLine(">voice.stt_key=alpha beta gamma");
  assert.ok(!spacedStt.includes("alpha") && !spacedStt.includes("beta") && !spacedStt.includes("gamma"), spacedStt);
  assert.equal(maskLogLine("I (1) muse_ble: cmd voice.tts=fish -> ok"), "I (1) muse_ble: cmd voice.tts=fish -> ok");
});

test("readGadgetVersion keeps verified version even if afterFound throws or port.writable vanishes", async () => {
  const port = new FakeVoicePort({
    onCommand: (line, p) => {
      if (line === ">version") {
        p.emit("@version 1.2.3\r\n");
        return true;
      }
      return false;
    },
  });
  const found = await readGadgetVersion(port, {
    firstAskMs: 0,
    timeoutMs: 1000,
    afterFound: async () => {
      throw new Error("simulated post-flash hook failure");
    },
  });
  assert.deepEqual(found, { version: "1.2.3", source: "answer" });
  assert.equal(port.closed, true);

  let sendResult = "unset";
  const gone = new FakeVoicePort({
    onCommand: (line, p) => {
      if (line === ">version") {
        p.emit("@version 2.0.0\r\n");
        Object.defineProperty(p, "writable", { get: () => null });
        return true;
      }
      return false;
    },
  });
  const foundGone = await readGadgetVersion(gone, {
    firstAskMs: 0,
    timeoutMs: 1000,
    afterFound: async ({ sendCommand }) => {
      sendResult = await sendCommand("ui_lang=zh_hk", (l) => l.includes("ok"), 100);
    },
  });
  assert.deepEqual(foundGone, { version: "2.0.0", source: "answer" });
  assert.equal(sendResult, null);
  assert.equal(gone.closed, true);
});

test("parseCommandReply matches firmware secret and non-secret reply formats", () => {
  assert.deepEqual(parseCommandReply("I (12) muse_ble: cmd voice.stt_key -> ok", "voice.stt_key", "secret"), { ok: true });
  assert.deepEqual(
    parseCommandReply("I (12) muse_ble: cmd voice.tts_key -> error: bad value", "voice.tts_key", "secret"),
    { ok: false, error: "error: bad value" },
  );
  assert.deepEqual(parseCommandReply("I (14) muse_ble: cmd ui_lang=zh_hk -> ok", "ui_lang", "zh_hk"), { ok: true });
  assert.deepEqual(
    parseCommandReply("I (14) muse_ble: cmd voice.stt -> error: busy: another setup is running, try again", "voice.stt", "gemini"),
    { ok: false, error: "error: busy: another setup is running, try again" },
  );
  assert.equal(parseCommandReply("I (14) muse_ble: cmd voice.tts=fish -> ok", "voice.stt", "gemini"), null);
});

test("VoiceConfigSession reads status, applies form with masked logs, tests voice, and closes cleanly", async () => {
  const logs = [];
  const port = new FakeVoicePort();
  const session = new VoiceConfigSession(port, {
    timeout: 200,
    onLog: (line) => logs.push(line),
    testObserveMs: 15,
  });
  await session.connect();
  assert.deepEqual(port.options, { baudRate: 115200 });
  assert.deepEqual(port.signals, { dataTerminalReady: false, requestToSend: false });

  const before = await session.queryStatus();
  assert.equal(before.stt_key_set, false);
  assert.equal(before.tts_key_set, false);

  const after = await session.applyForm({
    uiLang: "zh_hk",
    stt: "gemini",
    sttKey: "AIzaSyLiveSecretKey_1234",
    sttModel: "gemini-2.5-flash-lite",
    tts: "azure",
    ttsKey: "AzureLiveSecretKey_5678",
    ttsModel: "",
    ttsVoice: "zh-HK-HiuMaanNeural",
    ttsRegion: "eastasia",
    ttsUrl: "",
    hint: true,
  });
  assert.equal(after.stt_key_set, true);
  assert.equal(after.tts_key_set, true);
  assert.equal(after.tts, "azure");
  assert.equal(after.tts_voice, "zh-HK-HiuMaanNeural");
  assert.ok(logs.length > 0);
  for (const line of logs) {
    assert.ok(!line.includes("AIzaSyLiveSecretKey_1234"), line);
    assert.ok(!line.includes("AzureLiveSecretKey_5678"), line);
  }

  await session.testVoice();
  assert.equal(port.commands.at(-1), ">voice.test");
  await session.close();
  assert.equal(port.closed, true);

  // Test error propagation from >voice.test.
  const busyPort = new FakeVoicePort({
    onCommand: (line, p) => {
      if (line === ">voice.test") {
        p.emit("I (20) muse_ble: cmd voice.test= -> error: busy or not ready\r\n");
        return true;
      }
      return false;
    },
  });
  const s2 = new VoiceConfigSession(busyPort, {
    timeout: 200,
    bootSettleMs: 0,
    bootReadyTimeoutMs: 100,
    testRetryDelayMs: 10,
  });
  await s2.connect();
  await assert.rejects(s2.testVoice(), /busy or not ready/);
  assert.equal(busyPort.commands.filter((c) => c === ">voice.test").length, 2);
  await s2.close();
  assert.equal(busyPort.closed, true);
});

test("VoiceConfigSession.testVoice() waits for muse: ready: after rst:0x15 boot reset", async () => {
  const logs = [];
  let ready = false;
  const port = new FakeVoicePort({
    onCommand: (line, p) => {
      if (line === ">voice.test") {
        if (!ready) {
          p.emit("I (20) muse_ble: cmd voice.test= -> error: busy or not ready\r\n");
        } else {
          p.emit("I (30) muse_ble: cmd voice.test= -> ok\r\n");
        }
        return true;
      }
      return false;
    },
  });
  const session = new VoiceConfigSession(port, {
    timeout: 300,
    onLog: (l) => logs.push(l),
    bootSettleMs: 100,
    bootReadyTimeoutMs: 500,
    testRetryDelayMs: 10,
    testObserveMs: 15,
  });
  await session.connect();
  // Simulate USB-UART reset banner arriving just after open, then muse: ready: later.
  setTimeout(() => port.emit("ESP-ROM:esp32s3-20210327\r\nrst:0x15 (USB_UART_CHIP_RESET)\r\n"), 10);
  setTimeout(() => {
    ready = true;
    port.emit("I (3000) muse: ready: console active\r\n");
  }, 60);

  await session.testVoice();
  assert.equal(port.commands.filter((c) => c === ">voice.test").length, 1);
  assert.ok(logs.some((l) => l.includes("waiting for muse: ready:")));
  await session.close();
  assert.equal(port.closed, true);
});

test("VoiceConfigSession.testVoice() retries once on busy or not ready and succeeds on retry", async () => {
  const logs = [];
  let attempts = 0;
  const port = new FakeVoicePort({
    onCommand: (line, p) => {
      if (line === ">voice.test") {
        attempts++;
        if (attempts === 1) {
          p.emit("I (20) muse_ble: cmd voice.test= -> error: busy or not ready\r\n");
          setTimeout(() => p.emit("I (300) muse: ready: console active\r\n"), 15);
        } else {
          p.emit("I (310) muse_ble: cmd voice.test= -> ok\r\n");
        }
        return true;
      }
      return false;
    },
  });
  const session = new VoiceConfigSession(port, {
    timeout: 300,
    onLog: (l) => logs.push(l),
    bootSettleMs: 0,
    bootReadyTimeoutMs: 500,
    testRetryDelayMs: 500,
    testObserveMs: 15,
  });
  await session.connect();
  const started = Date.now();
  await session.testVoice();
  const elapsed = Date.now() - started;
  assert.equal(attempts, 2);
  assert.ok(elapsed < 400, `expected early retry on muse: ready:, got ${elapsed}ms`);
  assert.ok(logs.some((l) => l.includes("retrying >voice.test")));
  await session.close();
  assert.equal(port.closed, true);
});

test("VoiceConfigSession.testVoice() observes async hk_tts error and completion lines", async () => {
  const errPort = new FakeVoicePort({
    onCommand: (line, p) => {
      if (line === ">voice.test") {
        p.emit("I (310) muse_ble: cmd voice.test= -> ok\r\n");
        setTimeout(() => {
          p.emit("W (1200) hk_tts: TTS MiniMax API error: status_code=2013 status_msg=invalid voice_id (model=speech-2.8-turbo voice=bad)\r\n");
        }, 15);
        return true;
      }
      return false;
    },
  });
  const sErr = new VoiceConfigSession(errPort, {
    timeout: 200,
    bootSettleMs: 0,
    testObserveMs: 500,
  });
  await sErr.connect();
  const resErr = await sErr.testVoice();
  assert.equal(resErr.ok, false);
  assert.match(resErr.detail, /status_code=2013/);
  await sErr.close();

  const okPort = new FakeVoicePort({
    onCommand: (line, p) => {
      if (line === ">voice.test") {
        p.emit("I (310) muse_ble: cmd voice.test= -> ok\r\n");
        setTimeout(() => {
          p.emit("I (900) hk_tts: minimax chunk 0 done: 18432 bytes\r\n");
        }, 15);
        return true;
      }
      return false;
    },
  });
  const sOk = new VoiceConfigSession(okPort, {
    timeout: 200,
    bootSettleMs: 0,
    testObserveMs: 500,
  });
  await sOk.connect();
  const started = Date.now();
  const resOk = await sOk.testVoice();
  assert.equal(resOk.ok, true);
  assert.match(resOk.detail, /chunk 0 done/);
  assert.ok(Date.now() - started < 300);
  await sOk.close();
});

test("VoiceConfigSession.close() does not close an unopened or already-rolled-back port", async () => {
  let openFailCloses = 0;
  const openFailPort = {
    readable: null,
    writable: null,
    async open() { throw new Error("port busy"); },
    async close() { openFailCloses++; throw new Error("not open"); },
  };
  const s1 = new VoiceConfigSession(openFailPort, { timeout: 100 });
  await assert.rejects(s1.connect({ openTimeoutMs: 0 }), /port busy/);
  await s1.close();
  assert.equal(openFailCloses, 0);

  let readerFailCloses = 0;
  const readerFailPort = {
    readable: { getReader() { throw new Error("stream locked"); } },
    writable: { getWriter() { return { releaseLock() {} }; } },
    async open() {},
    async setSignals() {},
    async close() {
      readerFailCloses++;
      if (readerFailCloses > 1) throw new Error("already closed");
    },
  };
  const s2 = new VoiceConfigSession(readerFailPort, { timeout: 100 });
  await assert.rejects(s2.connect({ openTimeoutMs: 0 }), /stream locked/);
  await s2.close();
  assert.equal(readerFailCloses, 1);
});

test("boards.json contains exactly 1 entry: muse-waveshare-s3-175c", async () => {
  const boards = JSON.parse(await readFile(path.join(dir, "boards.json"), "utf8"));
  assert.equal(boards.length, 1);
  assert.equal(boards[0].board, "muse-waveshare-s3-175c");
  assert.deepEqual(boards[0].usb, ["303a:1001"]);
});

test("index.html keeps strict CSP and 5-step HK workshop controls", async () => {
  const html = await readFile(path.join(dir, "index.html"), "utf8");
  assert.match(
    html,
    /<meta http-equiv="Content-Security-Policy" content="default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'none'">/,
  );
  for (const id of [
    "step-install",
    "step-token",
    "step-voice",
    "step-settings",
    "step-avatar",
    "post-flash-zh-hk",
    "clear-all-keys",
    "voice-read",
    "voice-write",
    "voice-test",
    "voice-stt",
    "voice-stt-key",
    "voice-tts",
    "voice-tts-key",
    "voice-tts-key-note",
    "voice-tts-switch-warn",
    "voice-tts-minimax-fields",
    "voice-minimax-model",
    "voice-minimax-voice",
    "voice-minimax-voice-custom",
    "voice-stt-local-fields",
    "voice-stt-url",
    "voice-stt-local-model",
    "voice-tts-edge-fields",
    "voice-edge-voice",
    "voice-edge-url",
    "voice-tts-gemini-fields",
    "voice-gemini-model",
    "voice-gemini-model-custom",
    "voice-gemini-voice",
    "voice-gemini-voice-custom",
    "voice-tts-local-fields",
    "voice-local-tts-url",
    "voice-local-tts-model",
    "voice-local-tts-voice",
    "voice-tts-azure-fields",
    "voice-azure-region",
    "voice-azure-region-custom",
    "voice-tts-url",
    "voice-tts-speed-row",
    "voice-tts-speed",
    "voice-tts-speed-out",
    "voice-tts-tone-row",
    "voice-tts-pitch-row",
    "voice-tts-pitch",
    "voice-tts-pitch-out",
    "voice-tts-tone",
    "avatar-tab-pet",
    "avatar-tab-upload",
    "avatar-pet-panel",
    "avatar-upload-panel",
    "avatar-pet",
    "avatar-hat",
    "avatar-wear",
    "avatar-palette",
    "avatar-dropzone",
    "avatar-file",
    "avatar-profile",
    "avatar-colors",
    "avatar-fit",
    "avatar-remove-white",
    "avatar-dither",
    "avatar-install",
    "avatar-restore",
    "avatar-download",
    "avatar-progress",
    "avatar-status",
    "avatar-preview",
    "avatar-preview-actions",
    "avatar-pack-info",
    "save-log",
    "save-log-voice",
    "save-log-footer",
    "backup-details",
  ]) {
    assert.ok(html.includes(`id="${id}"`), `missing #${id}`);
  }
  assert.match(html, /<option value="edge_cf" selected data-i18n="voice\.ttsEdgeCf">/);
  assert.match(html, /<option value="minimax" data-i18n="voice\.ttsMinimax">/);
  assert.match(html, /id="voice-edge-url"[^>]*value="https:\/\/hey-muse-hk-tts\.aiken-5d6\.workers\.dev\/v1\/audio\/speech"/);
  assert.match(html, /<select id="voice-minimax-model">/);
  assert.match(html, /<select id="voice-minimax-voice">/);
  assert.match(html, /<select id="voice-edge-voice">/);
  assert.match(html, /<select id="voice-azure-region">/);
  assert.match(html, /<select id="voice-gemini-model">/);
  assert.match(html, /<select id="voice-gemini-voice">/);
  assert.doesNotMatch(html, /voice-tts-fish-fields/);
  assert.match(html, /<a id="commit" href="https:\/\/github\.com\/KenAir\/hey-muse-175c-hk">main<\/a>/);
  assert.match(html, /<option value="muse" selected data-i18n="voice\.sttMuse">/);
  assert.match(html, /data-i18n="backup\.durationWarning"/);
  assert.match(html, /id="post-flash-zh-hk"[^>]*\bchecked\b/);
  assert.doesNotMatch(html, /id="token-remember"[^>]*\bchecked\b/);
});

test("stamp_modules.py stamps voice-config.js imports cleanly", async (t) => {
  const site = await mkdtemp(path.join(tmpdir(), "wf-stamp-"));
  t.after(() => rm(site, { recursive: true, force: true }));
  for (const name of await readdir(dir)) {
    if (name.endsWith(".js") || name === "index.html") {
      await copyFile(path.join(dir, name), path.join(site, name));
    }
  }
  const py = process.platform === "win32" ? "python" : "python3";
  execFileSync(py, [path.join(dir, "stamp_modules.py"), site, "abc1234"]);
  const pageJs = await readFile(path.join(site, "page.js"), "utf8");
  const voiceJs = await readFile(path.join(site, "voice-config.js"), "utf8");
  const avatarPetsJs = await readFile(path.join(site, "avatar-pets.js"), "utf8");
  const avatarUploadJs = await readFile(path.join(site, "avatar-upload.js"), "utf8");
  assert.match(pageJs, /\.\/voice-config\.js\?v=abc1234/);
  assert.match(pageJs, /\.\/avatar-pack\.js\?v=abc1234/);
  assert.match(pageJs, /\.\/avatar-pets\.js\?v=abc1234/);
  assert.match(pageJs, /\.\/avatar-upload\.js\?v=abc1234/);
  assert.match(voiceJs, /\.\/flasher-core\.js\?v=abc1234/);
  assert.match(voiceJs, /\.\/i18n\.js\?v=abc1234/);
  assert.match(avatarPetsJs, /\.\/avatar-pack\.js\?v=abc1234/);
  assert.match(avatarUploadJs, /\.\/avatar-pack\.js\?v=abc1234/);
  assert.match(avatarUploadJs, /\.\/i18n\.js\?v=abc1234/);
});
