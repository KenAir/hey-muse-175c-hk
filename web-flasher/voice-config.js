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

// Pure Cantonese voice provisioning logic (no DOM), matching the wired-USB
// console protocol in esp32/components/muse_hk_voice/hk_console.c,
// hk_voice_config.c, and esp32/components/muse/muse_ble.c.

import { redactText } from "./flasher-core.js";
import { LocalizedError } from "./i18n.js";

export const HK_KEY_MAX = 512;
export const HK_MODEL_MAX = 48;
export const HK_VOICE_MAX = 96;
export const HK_REGION_MAX = 24;
export const HK_URL_MAX = 192;

export const STT_MODES = Object.freeze(["muse", "gemini", "local"]);
export const TTS_MODES = Object.freeze(["minimax", "gemini", "azure", "relay", "off"]);
export const UI_TTS_MODES = Object.freeze(["minimax", "edge_cf", "gemini", "azure", "local_ai", "relay", "off"]);
export const UI_LANGS = Object.freeze(["zh_hk", "en"]);
export const STT_MODELS = Object.freeze(["gemini-2.5-flash-lite", "gemini-2.5-flash"]);
export const LOCAL_STT_DEFAULT_MODEL = "whisper-1";
export const LOCAL_STT_PRESETS = Object.freeze({
  strata: Object.freeze({ url: "http://192.168.1.100:8080/v1/chat/completions", model: "qwen3.8-flash-next-iq3_s" }),
  lmstudio: Object.freeze({ url: "http://192.168.1.100:1234/v1/chat/completions", model: "local-model" }),
  ollama: Object.freeze({ url: "http://192.168.1.100:11434/v1/chat/completions", model: "gemma3n" }),
  whisper: Object.freeze({ url: "http://192.168.1.100:8000/v1/audio/transcriptions", model: "whisper-1" }),
});
export const MINIMAX_MODELS = Object.freeze([
  "speech-2.8-turbo",
  "speech-2.6-turbo",
  "speech-02-turbo",
  "speech-2.8-hd",
]);
export const MINIMAX_DEFAULT_MODEL = "speech-2.8-turbo";
export const MINIMAX_VOICES = Object.freeze([
  "Cantonese_CuteGirl",
  "Cantonese_GentleLady",
  "Cantonese_KindWoman",
  "Cantonese_PlayfulMan",
  "Cantonese_ProfessionalHost（F)",
  "Cantonese_ProfessionalHost（M)",
]);
export const EDGE_VOICES = Object.freeze([
  "zh-HK-HiuGaaiNeural",
  "zh-HK-HiuMaanNeural",
  "zh-HK-WanLungNeural",
]);
export const EDGE_DEFAULT_VOICE = "zh-HK-HiuGaaiNeural";
export const EDGE_DEFAULT_URL = "https://hey-muse-hk-tts.aiken-5d6.workers.dev/v1/audio/speech";
export const GEMINI_TTS_MODELS = Object.freeze([
  "gemini-2.5-flash-preview-tts",
  "gemini-2.5-pro-preview-tts",
]);
export const GEMINI_TTS_DEFAULT_MODEL = "gemini-2.5-flash-preview-tts";
export const GEMINI_TTS_VOICES = Object.freeze([
  "Aoede",
  "Zephyr",
  "Kore",
  "Leda",
  "Puck",
  "Charon",
  "Fenrir",
  "Orus",
]);
export const GEMINI_TTS_DEFAULT_VOICE = "Aoede";
export const LOCAL_TTS_PRESETS = Object.freeze({
  strata: Object.freeze({ url: "http://192.168.1.100:8080/v1/audio/speech", model: "tts-1", voice: "zh-HK-HiuGaaiNeural" }),
  lmstudio: Object.freeze({ url: "http://192.168.1.100:1234/v1/audio/speech", model: "tts-1", voice: "alloy" }),
  ollama: Object.freeze({ url: "http://192.168.1.100:11434/v1/audio/speech", model: "tts-1", voice: "alloy" }),
  kokoro: Object.freeze({ url: "http://192.168.1.100:8880/v1/audio/speech", model: "kokoro", voice: "zf_xiaoxiao" }),
});
export const RELAY_DEFAULT_MODEL = "tts-1";
export const AZURE_REGIONS = Object.freeze(["eastasia", "southeastasia", "eastus", "japaneast"]);
export const AZURE_DEFAULT_REGION = "eastasia";
export const TTS_SPEED_MIN = 70;
export const TTS_SPEED_MAX = 140;
export const TTS_SPEED_DEFAULT = 100;
export const TTS_PITCH_MIN = -15;
export const TTS_PITCH_MAX = 15;
export const TTS_PITCH_DEFAULT = 0;
export const TTS_TONES = Object.freeze(["neutral", "cheerful", "excited", "gentle", "whisper"]);
export const TTS_DEFAULT_TONE = "neutral";
export const AZURE_VOICES = Object.freeze([
  Object.freeze({ id: "zh-HK-HiuMaanNeural", labelKey: "voice.azure.hiumaan" }),
  Object.freeze({ id: "zh-HK-HiuGaaiNeural", labelKey: "voice.azure.hiugaai" }),
  Object.freeze({ id: "zh-HK-WanLungNeural", labelKey: "voice.azure.wanlung" }),
]);

const SECRET_VOICE_COMMANDS = new Set(["voice.stt_key", "voice.tts_key"]);
const BOOT_BANNER = /rst:0x|ESP-ROM:/;
const isBootLine = (line) => BOOT_BANNER.test(line);
const isReadyLine = (line) => line.includes("muse: ready:");
const isDeviceReplyLine = (line) => line.includes("@voice ") || line.includes("cmd ");
const isTtsChunkDoneLine = (line) => /\bhk_tts:\s+\S+\s+chunk\s+\d+\s+done:/.test(line);
const isTtsFailureLine = (line) =>
  /\bhk_tts:\s+TTS\s+(?:MiniMax API error|Gemini API returned|HTTP status|open failed|write failed|fetch_headers failed|empty response|read failed|stream ended early|body build failed|SSML build failed|invalid |unsupported )/i.test(line)
  || /\bmuse_chat:\s+speech failed\b/i.test(line);
// eslint-disable-next-line no-control-regex
const ESCAPES = /\x1b\[[0-?]*[ -/]*[@-~]/g;
const MAX_LINE = 65536;

export const maskLogLine = (line) => redactText(line);

const UTF8_ENCODER = new TextEncoder();

// Mirrors hk_voice_token_safe() in hk_voice_config.c: UTF-8 byte length <= maxLen,
// rejecting ASCII control chars (< 0x20 or 0x7F) while permitting spaces and UTF-8 voice IDs
// such as Cantonese_ProfessionalHost（F).
export function validateTokenSafe(value, maxLen) {
  if (typeof value !== "string") return false;
  const bytes = UTF8_ENCODER.encode(value);
  if (bytes.length > maxLen) return false;
  for (let i = 0; i < bytes.length; i++) {
    const b = bytes[i];
    if (b < 0x20 || b === 0x7f) return false;
  }
  return true;
}

// API keys never contain spaces or control characters.
export function validateKeySafe(value, maxLen = HK_KEY_MAX) {
  if (typeof value !== "string" || value.length > maxLen) return false;
  for (let i = 0; i < value.length; i++) {
    const code = value.charCodeAt(i);
    if (code <= 0x20 || code >= 0x7f) return false;
  }
  return true;
}

export function validateRegion(region) {
  if (typeof region !== "string" || region.length > HK_REGION_MAX) return false;
  return /^[a-z0-9-]*$/.test(region);
}

function parseBoundedInt(value, min, max, allowMinus) {
  let n;
  if (typeof value === "number") {
    if (!Number.isInteger(value)) return null;
    n = value;
  } else if (typeof value === "string") {
    const trimmed = value.trim();
    const re = allowMinus ? /^[+-]?[0-9]+$/ : /^\+?[0-9]+$/;
    if (!re.test(trimmed)) return null;
    n = Number(trimmed);
    if (!Number.isSafeInteger(n)) return null;
  } else {
    return null;
  }
  return n >= min && n <= max ? n : null;
}

export const validateTtsSpeed = (value) => parseBoundedInt(value, TTS_SPEED_MIN, TTS_SPEED_MAX, false) !== null;
export const validateTtsPitch = (value) => parseBoundedInt(value, TTS_PITCH_MIN, TTS_PITCH_MAX, true) !== null;
export const validateTtsTone = (value) => typeof value === "string" && TTS_TONES.includes(value);

export function formatTtsSpeed(speed) {
  const n = parseBoundedInt(speed, TTS_SPEED_MIN, TTS_SPEED_MAX, false) ?? TTS_SPEED_DEFAULT;
  return `${n}% (${(n / 100).toFixed(2)}x)`;
}

export function formatTtsPitch(pitch) {
  const n = parseBoundedInt(pitch, TTS_PITCH_MIN, TTS_PITCH_MAX, true) ?? TTS_PITCH_DEFAULT;
  return n > 0 ? `+${n}%` : `${n}%`;
}

export function detectUiTtsMode(status) {
  if (!status || !status.tts) return "off";
  if (status.tts === "relay") {
    const url = status.tts_url || "";
    if (/^http:\/\//i.test(url)) {
      return "local_ai";
    }
    if (EDGE_VOICES.includes(status.tts_voice) || /workers\.dev/i.test(url)) {
      return "edge_cf";
    }
  }
  return status.tts;
}

const KEY_REQUIRED_TTS_MODES = new Set(["minimax", "gemini", "azure"]);

export const isTtsKeyMissing = (status) =>
  Boolean(status && KEY_REQUIRED_TTS_MODES.has(status.tts) && !status.tts_key_set);

function parsePort(portText) {
  if (!/^[1-9][0-9]{0,4}$/.test(portText)) return false;
  const port = Number(portText);
  return port >= 1 && port <= 65535;
}

function parseIpv4WithOptionalPort(authority) {
  const match = /^([0-9]{1,3})\.([0-9]{1,3})\.([0-9]{1,3})\.([0-9]{1,3})(?::([0-9]+))?$/.exec(authority);
  if (!match) return null;
  const octets = [];
  for (let i = 1; i <= 4; i++) {
    const part = match[i];
    if (part.length > 1 && part[0] === "0") return null;
    const n = Number(part);
    if (n > 255) return null;
    octets.push(n);
  }
  if (match[5] !== undefined && !parsePort(match[5])) return null;
  return octets;
}

function isPrivateIpv4(octets) {
  if (octets[0] === 10) return true;
  if (octets[0] === 192 && octets[1] === 168) return true;
  if (octets[0] === 172 && octets[1] >= 16 && octets[1] <= 31) return true;
  if (octets[0] === 127 && octets[1] === 0 && octets[2] === 0 && octets[3] === 1) return true;
  return false;
}

function authorityOf(rest) {
  let len = 0;
  while (len < rest.length && rest[len] !== "/" && rest[len] !== "?" && rest[len] !== "#") len++;
  return rest.slice(0, len);
}

// Mirrors hk_voice_url_allowed() in esp32/components/muse_hk_voice/hk_voice_config.c.
export function validateRelayUrl(url) {
  if (typeof url !== "string") return false;
  if (url === "") return true;
  if (url.length > HK_URL_MAX) return false;
  for (let i = 0; i < url.length; i++) {
    const code = url.charCodeAt(i);
    if (code <= 0x20 || code >= 0x7f) return false;
  }
  if (url.startsWith("https://")) {
    const auth = authorityOf(url.slice(8));
    if (!auth || auth.includes("@") || auth.includes("\\")) return false;
    if (auth.startsWith("[")) {
      const close = auth.indexOf("]");
      if (close <= 1) return false;
      const tail = auth.slice(close + 1);
      return tail === "" || (tail.startsWith(":") && parsePort(tail.slice(1)));
    }
    const colon = auth.indexOf(":");
    if (colon < 0) return true;
    if (colon === 0) return false;
    return parsePort(auth.slice(colon + 1));
  }
  if (url.startsWith("http://")) {
    const auth = authorityOf(url.slice(7));
    if (!auth || auth.includes("@") || auth.includes("\\")) return false;
    const octets = parseIpv4WithOptionalPort(auth);
    return octets !== null && isPrivateIpv4(octets);
  }
  return false;
}

export function parseVoiceStatus(line) {
  const clean = String(line ?? "").replace(ESCAPES, "").replace(/\r$/, "");
  const at = clean.indexOf("@voice ");
  if (at < 0) return null;
  let parsed;
  try {
    parsed = JSON.parse(clean.slice(at + 7));
  } catch {
    throw new LocalizedError("voice.error.status");
  }
  if (!parsed || typeof parsed !== "object" || Array.isArray(parsed) || "error" in parsed) {
    throw new LocalizedError("voice.error.status");
  }
  const uiLang = parsed.ui_lang ?? "zh_hk";
  if (!UI_LANGS.includes(uiLang)) throw new LocalizedError("voice.error.status");
  if (!STT_MODES.includes(parsed.stt)) throw new LocalizedError("voice.error.status");
  if (!TTS_MODES.includes(parsed.tts)) throw new LocalizedError("voice.error.status");
  if (typeof parsed.stt_key_set !== "boolean" || typeof parsed.tts_key_set !== "boolean") {
    throw new LocalizedError("voice.error.status");
  }
  const ttsSpeed = typeof parsed.tts_speed === "number"
    ? parseBoundedInt(parsed.tts_speed, TTS_SPEED_MIN, TTS_SPEED_MAX, false)
    : null;
  const ttsPitch = typeof parsed.tts_pitch === "number"
    ? parseBoundedInt(parsed.tts_pitch, TTS_PITCH_MIN, TTS_PITCH_MAX, true)
    : null;
  const ttsTone = validateTtsTone(parsed.tts_tone) ? parsed.tts_tone : TTS_DEFAULT_TONE;
  return {
    ui_lang: uiLang,
    stt: parsed.stt,
    stt_key_set: parsed.stt_key_set,
    stt_model: typeof parsed.stt_model === "string" && parsed.stt_model ? parsed.stt_model : STT_MODELS[0],
    stt_url: typeof parsed.stt_url === "string" ? parsed.stt_url : "",
    tts: parsed.tts,
    tts_key_set: parsed.tts_key_set,
    tts_model: typeof parsed.tts_model === "string" ? parsed.tts_model : "",
    tts_voice: typeof parsed.tts_voice === "string" ? parsed.tts_voice : "",
    tts_region: typeof parsed.tts_region === "string" ? parsed.tts_region : AZURE_DEFAULT_REGION,
    tts_url: typeof parsed.tts_url === "string" ? parsed.tts_url : "",
    tts_speed: ttsSpeed ?? TTS_SPEED_DEFAULT,
    tts_pitch: ttsPitch ?? TTS_PITCH_DEFAULT,
    tts_tone: ttsTone,
    hint: typeof parsed.hint === "boolean" ? parsed.hint : true,
  };
}

export function buildVoiceCommands(form = {}) {
  const uiLang = form.uiLang ?? "zh_hk";
  const stt = form.stt ?? "muse";
  const sttKey = form.clearSttKey ? "" : (form.sttKey ?? "").trim();
  const defaultSttModel = stt === "local" ? LOCAL_STT_DEFAULT_MODEL : STT_MODELS[0];
  const sttModel = (form.sttModel === undefined ? defaultSttModel : String(form.sttModel)).trim();
  const sttUrl = (form.sttUrl ?? "").trim();
  const tts = form.tts ?? "gemini";
  const hint = form.hint === undefined ? true : Boolean(form.hint);

  if (!UI_LANGS.includes(uiLang)) throw new LocalizedError("voice.error.badValue");
  if (!STT_MODES.includes(stt)) throw new LocalizedError("voice.error.badValue");
  if (!UI_TTS_MODES.includes(tts)) throw new LocalizedError("voice.error.badValue");
  if (!validateKeySafe(sttKey, HK_KEY_MAX)) throw new LocalizedError("voice.error.key");
  if (!sttModel || !validateTokenSafe(sttModel, HK_MODEL_MAX)) throw new LocalizedError("voice.error.model");
  if (stt === "local" && (!sttUrl || !validateRelayUrl(sttUrl))) {
    throw new LocalizedError("voice.error.url");
  }

  const fwTts = tts === "edge_cf" || tts === "local_ai" ? "relay" : tts;
  const lines = [`>ui_lang=${uiLang}`, `>voice.stt=${stt}`];
  if (form.clearSttKey) lines.push(">voice.stt_key=");
  else if (sttKey) lines.push(`>voice.stt_key=${sttKey}`);
  lines.push(`>voice.stt_model=${sttModel}`);
  if (stt === "local") {
    lines.push(`>voice.stt_url=${sttUrl}`);
  }
  lines.push(`>voice.tts=${fwTts}`);

  // Only validate and emit TTS fields belonging to the selected provider so hidden
  // inputs cannot block saves or clobber settings saved for another provider.
  if (tts !== "off") {
    const ttsKey = form.clearTtsKey ? "" : (form.ttsKey ?? "").trim();
    if (!validateKeySafe(ttsKey, HK_KEY_MAX)) throw new LocalizedError("voice.error.key");

    if (tts === "minimax") {
      const ttsModel = (form.ttsModel === undefined ? MINIMAX_DEFAULT_MODEL : String(form.ttsModel)).trim() || MINIMAX_DEFAULT_MODEL;
      const ttsVoice = (form.ttsVoice === undefined ? MINIMAX_VOICES[0] : String(form.ttsVoice)).trim();
      if (!validateTokenSafe(ttsModel, HK_MODEL_MAX)) throw new LocalizedError("voice.error.model");
      if (!validateTokenSafe(ttsVoice, HK_VOICE_MAX)) throw new LocalizedError("voice.error.voice");
      if (form.clearTtsKey) lines.push(">voice.tts_key=");
      else if (ttsKey) lines.push(`>voice.tts_key=${ttsKey}`);
      lines.push(`>voice.tts_model=${ttsModel}`);
      lines.push(`>voice.tts_voice=${ttsVoice}`);
    } else if (tts === "edge_cf") {
      const ttsVoice = (form.ttsVoice === undefined ? EDGE_DEFAULT_VOICE : String(form.ttsVoice)).trim() || EDGE_DEFAULT_VOICE;
      const ttsUrl = (form.ttsUrl === undefined ? EDGE_DEFAULT_URL : String(form.ttsUrl)).trim();
      if (!validateTokenSafe(ttsVoice, HK_VOICE_MAX)) throw new LocalizedError("voice.error.voice");
      if (!validateRelayUrl(ttsUrl)) throw new LocalizedError("voice.error.url");
      if (form.clearTtsKey) lines.push(">voice.tts_key=");
      else if (ttsKey) lines.push(`>voice.tts_key=${ttsKey}`);
      lines.push(`>voice.tts_model=${RELAY_DEFAULT_MODEL}`);
      lines.push(`>voice.tts_voice=${ttsVoice}`);
      lines.push(`>voice.tts_url=${ttsUrl}`);
    } else if (tts === "gemini") {
      const ttsModel = (form.ttsModel === undefined ? GEMINI_TTS_DEFAULT_MODEL : String(form.ttsModel)).trim() || GEMINI_TTS_DEFAULT_MODEL;
      const ttsVoice = (form.ttsVoice === undefined ? GEMINI_TTS_DEFAULT_VOICE : String(form.ttsVoice)).trim() || GEMINI_TTS_DEFAULT_VOICE;
      if (!validateTokenSafe(ttsModel, HK_MODEL_MAX)) throw new LocalizedError("voice.error.model");
      if (!validateTokenSafe(ttsVoice, HK_VOICE_MAX)) throw new LocalizedError("voice.error.voice");
      if (form.clearTtsKey) lines.push(">voice.tts_key=");
      else if (ttsKey) lines.push(`>voice.tts_key=${ttsKey}`);
      lines.push(`>voice.tts_model=${ttsModel}`);
      lines.push(`>voice.tts_voice=${ttsVoice}`);
    } else if (tts === "azure") {
      const ttsVoice = (form.ttsVoice ?? "").trim();
      const ttsRegion = (form.ttsRegion === undefined ? AZURE_DEFAULT_REGION : String(form.ttsRegion)).trim();
      if (!validateTokenSafe(ttsVoice, HK_VOICE_MAX)) throw new LocalizedError("voice.error.voice");
      if (!validateRegion(ttsRegion)) throw new LocalizedError("voice.error.region");
      if (form.clearTtsKey) lines.push(">voice.tts_key=");
      else if (ttsKey) lines.push(`>voice.tts_key=${ttsKey}`);
      lines.push(`>voice.tts_voice=${ttsVoice}`);
      lines.push(`>voice.tts_region=${ttsRegion}`);
    } else if (tts === "local_ai" || tts === "relay") {
      const ttsModel = (form.ttsModel ?? "").trim() || RELAY_DEFAULT_MODEL;
      const ttsVoice = (form.ttsVoice ?? "").trim();
      const ttsUrl = (form.ttsUrl ?? "").trim();
      if (!validateTokenSafe(ttsModel, HK_MODEL_MAX)) throw new LocalizedError("voice.error.model");
      if (!validateTokenSafe(ttsVoice, HK_VOICE_MAX)) throw new LocalizedError("voice.error.voice");
      if ((tts === "local_ai" && !ttsUrl) || !validateRelayUrl(ttsUrl)) throw new LocalizedError("voice.error.url");
      if (form.clearTtsKey) lines.push(">voice.tts_key=");
      else if (ttsKey) lines.push(`>voice.tts_key=${ttsKey}`);
      lines.push(`>voice.tts_model=${ttsModel}`);
      lines.push(`>voice.tts_voice=${ttsVoice}`);
      lines.push(`>voice.tts_url=${ttsUrl}`);
    }

    const ttsSpeedRaw = form.ttsSpeed === undefined ? TTS_SPEED_DEFAULT : form.ttsSpeed;
    const ttsSpeed = parseBoundedInt(ttsSpeedRaw, TTS_SPEED_MIN, TTS_SPEED_MAX, false);
    if (ttsSpeed === null) throw new LocalizedError("voice.error.speed");
    lines.push(`>voice.tts_speed=${ttsSpeed}`);

    const emitPitch = tts === "azure" || tts === "minimax" || form.ttsPitch !== undefined;
    if (emitPitch) {
      const ttsPitchRaw = form.ttsPitch === undefined ? TTS_PITCH_DEFAULT : form.ttsPitch;
      const ttsPitch = parseBoundedInt(ttsPitchRaw, TTS_PITCH_MIN, TTS_PITCH_MAX, true);
      if (ttsPitch === null) throw new LocalizedError("voice.error.pitch");
      lines.push(`>voice.tts_pitch=${ttsPitch}`);
    }

    const emitTone = tts === "gemini" || tts === "minimax" || form.ttsTone !== undefined;
    if (emitTone) {
      const ttsTone = form.ttsTone === undefined ? TTS_DEFAULT_TONE : form.ttsTone;
      if (!validateTtsTone(ttsTone)) throw new LocalizedError("voice.error.tone");
      lines.push(`>voice.tts_tone=${ttsTone}`);
    }
  }

  lines.push(`>voice.hint=${hint ? 1 : 0}`);
  return lines;
}

// Matches muse_ble.c report(): secret commands omit "=" and never echo the value.
export function parseCommandReply(line, cmd, val = "") {
  const clean = String(line ?? "").replace(ESCAPES, "").replace(/\r$/, "");
  const prefixes = SECRET_VOICE_COMMANDS.has(cmd)
    ? [`cmd ${cmd} -> `]
    : [`cmd ${cmd}=${val} -> `, `cmd ${cmd} -> `];
  for (const prefix of prefixes) {
    const at = clean.indexOf(prefix);
    if (at < 0) continue;
    const result = clean.slice(at + prefix.length).trim();
    return result === "ok" ? { ok: true } : { ok: false, error: result };
  }
  return null;
}

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export class VoiceConfigSession {
  constructor(
    port,
    {
      timeout = 4000,
      onLog = () => {},
      bootSettleMs = 350,
      bootReadyTimeoutMs = 6500,
      testRetryDelayMs = 2000,
      testObserveMs = 4500,
    } = {},
  ) {
    this.port = port;
    this.timeout = timeout;
    this.onLog = onLog;
    this.bootSettleMs = bootSettleMs;
    this.bootReadyTimeoutMs = bootReadyTimeoutMs;
    this.testRetryDelayMs = testRetryDelayMs;
    this.testObserveMs = testObserveMs;
    this.online = false;
    this.opened = false;
    this.booting = false;
    this.readySeen = false;
    this.sawDeviceResponse = false;
    this.waiters = new Set();
    this.buffer = "";
    this.decoder = new TextDecoder();
    this.writing = Promise.resolve();
    this.reading = null;
    this.reader = null;
    this.writer = null;
  }

  async connect({ openTimeoutMs = 3000, openRetryMs = 100 } = {}) {
    const deadline = Date.now() + openTimeoutMs;
    for (;;) {
      try {
        await this.port.open({ baudRate: 115200 });
        this.opened = true;
        break;
      } catch (e) {
        const remaining = deadline - Date.now();
        if (e?.name === "InvalidStateError" && !this.port.readable && !this.port.writable && remaining > 0) {
          await sleep(Math.min(openRetryMs, remaining));
          continue;
        }
        throw new LocalizedError("error.OPEN", { error: e?.message || e?.name || String(e) });
      }
    }
    await this.port.setSignals?.({ dataTerminalReady: false, requestToSend: false }).catch(() => {});
    try {
      this.reader = this.port.readable.getReader();
      this.writer = this.port.writable.getWriter();
    } catch (e) {
      this.reader?.releaseLock();
      this.reader = null;
      await this.port.close().then(() => { this.opened = false; }, () => {});
      throw new LocalizedError("error.OPEN", { error: e?.message || e?.name || String(e) });
    }
    this.online = true;
    this.reading = this.readLoop();
  }

  async readLoop() {
    try {
      while (this.online) {
        const { value, done } = await this.reader.read();
        if (done) break;
        this.feed(value);
      }
      if (this.online) this.fail(new LocalizedError("error.DISCONNECTED"));
    } catch (error) {
      if (this.online) this.fail(error);
    } finally {
      this.reader?.releaseLock();
    }
  }

  feed(bytes) {
    this.buffer += this.decoder.decode(bytes, { stream: true });
    let nl;
    while ((nl = this.buffer.indexOf("\n")) >= 0) {
      const line = this.buffer.slice(0, nl).replace(ESCAPES, "").replace(/\r$/, "");
      this.buffer = this.buffer.slice(nl + 1);
      if (line) this.onLog(maskLogLine(line));
      if (isBootLine(line)) {
        this.booting = true;
        this.readySeen = false;
      } else if (isReadyLine(line)) {
        this.booting = false;
        this.readySeen = true;
        this.sawDeviceResponse = true;
      } else if (isDeviceReplyLine(line)) {
        this.sawDeviceResponse = true;
      }
      for (const waiter of [...this.waiters]) {
        try {
          const hit = waiter.match(line);
          if (hit !== null) waiter.resolve(hit);
        } catch (error) {
          waiter.reject(error);
        }
      }
    }
    if (this.buffer.length > MAX_LINE) this.buffer = "";
  }

  fail(error) {
    this.online = false;
    for (const waiter of [...this.waiters]) waiter.reject(error);
  }

  sendLine(rawLine, match, timeout = this.timeout) {
    if (!this.online) return Promise.reject(new LocalizedError("error.NOT_CONNECTED"));
    this.onLog(maskLogLine(rawLine));
    let waiter;
    const response = new Promise((resolve, reject) => {
      const finish = (fn, result) => {
        clearTimeout(waiter.timer);
        this.waiters.delete(waiter);
        fn(result);
      };
      waiter = { match, resolve: (v) => finish(resolve, v), reject: (e) => finish(reject, e) };
      waiter.timer = setTimeout(() => waiter.reject(new LocalizedError("error.TIMEOUT")), timeout);
      this.waiters.add(waiter);
    });
    const write = this.writer.write(new TextEncoder().encode(`\n${rawLine}\n`));
    write.catch((e) => waiter.reject(e));
    this.writing = write.catch(() => {});
    return response;
  }

  async sendCommand(rawLine, timeout = this.timeout) {
    const body = rawLine.startsWith(">") ? rawLine.slice(1) : rawLine;
    const eq = body.indexOf("=");
    const cmd = eq >= 0 ? body.slice(0, eq) : body;
    const val = eq >= 0 ? body.slice(eq + 1) : "";
    const reply = await this.sendLine(`>${body}`, (line) => parseCommandReply(line, cmd, val), timeout);
    if (!reply.ok) {
      throw new LocalizedError("voice.error.command", { cmd, error: reply.error });
    }
  }

  async queryStatus(timeout = this.timeout) {
    let status = null;
    const reply = await this.sendLine(
      ">voice.status",
      (line) => {
        const parsed = parseVoiceStatus(line);
        if (parsed) {
          status = parsed;
          return null;
        }
        return parseCommandReply(line, "voice.status", "");
      },
      timeout,
    );
    if (!reply.ok) {
      throw new LocalizedError("voice.error.command", { cmd: "voice.status", error: reply.error });
    }
    if (!status) throw new LocalizedError("voice.error.status");
    return status;
  }

  async applyForm(form) {
    const commands = buildVoiceCommands(form);
    for (const line of commands) {
      await this.sendCommand(line);
    }
    return this.queryStatus();
  }

  waitForLine(match, maxMs) {
    return this.waitForMatch(match, maxMs).then((line) => line !== null);
  }

  waitForMatch(match, maxMs) {
    if (!this.online || maxMs <= 0) return Promise.resolve(null);
    return new Promise((resolve, reject) => {
      const finish = (fn, value) => {
        clearTimeout(waiter.timer);
        this.waiters.delete(waiter);
        fn(value);
      };
      const waiter = {
        match: (line) => (match(line) ? line : null),
        resolve: (v) => finish(resolve, v),
        reject: (e) => finish(reject, e),
      };
      waiter.timer = setTimeout(() => finish(resolve, null), maxMs);
      this.waiters.add(waiter);
    });
  }

  async testVoice(timeout = this.timeout, observeMs = this.testObserveMs) {
    if (!this.booting && !this.sawDeviceResponse && this.bootSettleMs > 0) {
      await this.waitForLine(
        (line) => isBootLine(line) || isReadyLine(line) || isDeviceReplyLine(line),
        this.bootSettleMs,
      );
    }
    if (this.booting && !this.readySeen && this.bootReadyTimeoutMs > 0) {
      this.onLog("device resetting; waiting for muse: ready:");
      await this.waitForLine(isReadyLine, this.bootReadyTimeoutMs);
    }
    try {
      await this.sendCommand(">voice.test", timeout);
    } catch (err) {
      const isBusy =
        err instanceof LocalizedError &&
        err.i18n?.key === "voice.error.command" &&
        /busy|not ready/i.test(String(err.i18n.params?.error ?? ""));
      if (!isBusy) throw err;
      this.onLog("device still booting or busy; waiting before retrying >voice.test");
      if (this.testRetryDelayMs > 0) {
        await this.waitForLine(isReadyLine, this.testRetryDelayMs);
      }
      await this.sendCommand(">voice.test", timeout);
    }
    if (observeMs > 0) {
      const outcome = await this.waitForMatch(
        (line) => isTtsChunkDoneLine(line) || isTtsFailureLine(line),
        observeMs,
      );
      if (outcome && isTtsFailureLine(outcome)) {
        return { ok: false, detail: outcome };
      }
      if (outcome) {
        return { ok: true, detail: outcome };
      }
    }
    return { ok: true, detail: "" };
  }

  close() {
    if (this.closed) return this.closed;
    this.online = false;
    for (const waiter of [...this.waiters]) {
      waiter.reject(new LocalizedError("error.CLOSED"));
    }
    this.closed = (async () => {
      await this.reader?.cancel().catch(() => {});
      if (this.reading) await this.reading;
      else this.reader?.releaseLock();
      let timer;
      await Promise.race([this.writing, new Promise((resolve) => { timer = setTimeout(resolve, this.timeout); })]);
      clearTimeout(timer);
      this.writer?.releaseLock();
      if (!this.opened) return;
      await this.port.close().then(
        () => { this.opened = false; },
        (e) => {
          throw new LocalizedError("error.CLOSE", { error: e?.message || e?.name || String(e) });
        },
      );
    })();
    return this.closed;
  }
}
