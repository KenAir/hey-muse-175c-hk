// Hey Muse 1.75C HK — Self-contained Cloudflare Worker (copy-paste into Dashboard).
// Generated from src/edge_drm.js + src/worker.js — zero external imports.

// Bit-exact JS port of edge-tts v7.4.3 Sec-MS-GEC v2 token generator
// (SEC_MS_GEC_VERSION = "2-143.0.3650.75").

export const TRUSTED_CLIENT_TOKEN = "6A5AA1D4EAFF4E9FB37E23D68491D6F4";
export const CHROMIUM_FULL_VERSION = "143.0.3650.75";
export const CHROMIUM_MAJOR_VERSION = "143";
export const SEC_MS_GEC_VERSION = `2-${CHROMIUM_FULL_VERSION}`;
export const EDGE_WSS_BASE =
  `https://speech.platform.bing.com/consumer/speech/synthesize/readaloud/edge/v1?TrustedClientToken=${TRUSTED_CLIENT_TOKEN}`;

const WIN_EPOCH = 11644473600;

const SHA256_INITIAL = [
  0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
  0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
];
const SHA256_STATE = [
  0xfd9fbea2, 0x91243ce7, 0xbe499094, 0xcd2e1e0a,
  0x6c006f49, 0x04bd35ab, 0xfeb0a7e4, 0x03effbd2,
];
const SHA256_SCHEDULE = [
  0xeb24bf9e, 0x1558691f, 0xa0c09ee2, 0x0cfa32ba,
  0xa622ee8c, 0xd1dd9491, 0xc0dd25a0, 0xf9e70ab6,
  0xf0c31573, 0x7058ce4e, 0x7188e606, 0x00e5ab33,
  0xd258b060, 0x72766564,
];
const SHA256_ROUND_CONSTANTS = [
  0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
  0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
  0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
  0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
  0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
  0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
  0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
  0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];
const SHA256_ADJUSTMENT = 0xc9dc06a7;
const SHA256_BLOCK_CONSTANTS = [
  ...SHA256_ROUND_CONSTANTS.slice(0, 14),
  SHA256_ADJUSTMENT,
  ...SHA256_ROUND_CONSTANTS.slice(15),
];
const SHA256_SIGMA0_ADJUSTMENT = 0x059c0b80;
const SHA256_SIGMA1_ADJUSTMENT = 0x000b92c0;

const CS64_COEFFICIENTS = [
  [0xe82e91b1, 0xb32700d0],
  [0x44de24c6, 0x88dff51d],
  [0x3beb65bc, 0x29514038],
  [0xc89c5933, 0xb328cbdf],
  [0x8d1ec211, 0xd405b4d5],
  [0x314ef5d5, 0x26e55f3c],
  [0xe92491b1, 0x607801c6],
  [0xf0a5b9d5, 0x82b2c1fb],
  [0x06064cf3, 0xfa51a3da],
  [0xda79fa60, 0x207cc464],
  [0xbed20560, 0x3c3c74f3],
  [0x89f9c9f8, 0xd2d14b61],
  [0x35fa38c6, 0xbb04a2c1],
  [0xcb49e3c6, 0xc5626167],
];
const CS64_FACTOR = 0x82893933;
const CS64_ADJUSTMENT0 = 0xf2f90b1a;
const CS64_ADJUSTMENT1 = 0x0b1a0000;

const u32 = (x) => x >>> 0;
const rotr = (x, n) => u32((x >>> n) | (x << (32 - n)));
const rol16 = (x) => u32((x << 16) | (x >>> 16));
const sigma0 = (x) => u32(rotr(x, 7) ^ rotr(x, 18) ^ (x >>> 3));
const sigma1 = (x) => u32(rotr(x, 17) ^ rotr(x, 19) ^ (x >>> 10));

function sha256Rounds(state, words, firstRound = 0) {
  let [a, b, c, d, e, f, g, h] = state;
  const k = firstRound === 14 ? SHA256_BLOCK_CONSTANTS : SHA256_ROUND_CONSTANTS;
  for (let i = firstRound; i < 64; i++) {
    const s1 = u32(rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25));
    const ch = u32((e & f) ^ (~e & g));
    const t1 = u32(h + s1 + ch + k[i] + words[i]);
    const s0 = u32(rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22));
    const maj = u32((a & b) ^ (a & c) ^ (b & c));
    const t2 = u32(s0 + maj);
    h = g;
    g = f;
    f = e;
    e = u32(d + t1);
    d = c;
    c = b;
    b = a;
    a = u32(t1 + t2);
  }
  return [a, b, c, d, e, f, g, h];
}

function expandSha256Schedule(words, firstWord = 16) {
  for (let i = firstWord; i < 64; i++) {
    words[i] = u32(sigma1(words[i - 2]) + words[i - 7] + sigma0(words[i - 15]) + words[i - 16]);
  }
}

function sha256Init(first7) {
  const words = new Array(64).fill(0);
  words[14] = u32((first7[0] << 16) | (first7[1] << 8) | first7[2]);
  words[15] = u32((first7[3] << 24) | (first7[4] << 16) | (first7[5] << 8) | first7[6]);
  for (let i = 16; i < 30; i++) {
    let val = SHA256_SCHEDULE[i - 16];
    if (i - 2 >= 14) {
      const s1 = sigma1(words[i - 2]);
      val = u32(val + (i === 16 ? u32(s1 ^ SHA256_SIGMA1_ADJUSTMENT) : s1));
    }
    if (i - 7 >= 14) {
      val = u32(val + words[i - 7]);
    }
    if (i - 15 >= 14) {
      const s0 = sigma0(words[i - 15]);
      val = u32(val + (i === 29 ? u32(s0 ^ SHA256_SIGMA0_ADJUSTMENT) : s0));
    }
    words[i] = val;
  }
  words[30] = u32(
    sigma1(words[28]) +
      words[23] +
      sigma0(words[15]) +
      words[14] +
      SHA256_ADJUSTMENT -
      SHA256_ROUND_CONSTANTS[14]
  );
  expandSha256Schedule(words, 31);
  const working = sha256Rounds(SHA256_STATE, words, 14);
  return SHA256_INITIAL.map((x, idx) => u32(x + working[idx]));
}

function sha256Digest(bytes) {
  const length = 57 + bytes.length;
  const tail = bytes.slice(7);
  const padZero = ((55 - length) % 64 + 64) % 64;
  const padded = new Uint8Array(tail.length + 1 + padZero + 8);
  padded.set(tail, 0);
  padded[tail.length] = 0x80;
  const bitLen = BigInt(length) * 8n;
  const dv = new DataView(padded.buffer);
  dv.setBigUint64(padded.length - 8, bitLen, false);

  let state = sha256Init(bytes.slice(0, 7));
  for (let off = 0; off < padded.length; off += 64) {
    const words = new Array(64);
    for (let i = 0; i < 16; i++) {
      words[i] = dv.getUint32(off + i * 4, false);
    }
    expandSha256Schedule(words, 16);
    const working = sha256Rounds(state, words, 0);
    state = state.map((x, idx) => u32(x + working[idx]));
  }
  const out = new Uint8Array(32);
  const outDv = new DataView(out.buffer);
  for (let i = 0; i < 8; i++) outDv.setUint32(i * 4, state[i], false);
  return out;
}

function wordsLe4Even(bytes) {
  const pad = (-bytes.length % 4 + 4) % 4;
  const padded = new Uint8Array(bytes.length + pad);
  padded.set(bytes, 0);
  const dv = new DataView(padded.buffer);
  const words = [];
  for (let i = 0; i < padded.length; i += 4) {
    words.push(dv.getUint32(i, true));
  }
  if (words.length % 2 === 1) words.push(0);
  return words;
}

function cs64Digest(bytes, digest) {
  const dv = new DataView(digest.buffer, digest.byteOffset, digest.byteLength);
  const keyA = u32(dv.getUint32(0, true) | 1);
  const keyB = u32(dv.getUint32(4, true) | 1);
  const factors = [u32(Math.imul(keyA, CS64_FACTOR)), u32(Math.imul(keyB, CS64_FACTOR))];
  const terms = CS64_COEFFICIENTS.map(([c], idx) => u32(Math.imul(c, factors[idx % 2])));
  const offsets = CS64_COEFFICIENTS.map(([, o]) => o);

  const prefixed = new Uint8Array(bytes.length + 1);
  prefixed[0] = 0;
  prefixed.set(bytes, 1);

  const words = wordsLe4Even(prefixed);
  for (let i = 0; i < words.length; i++) {
    const w = words[i];
    let term = u32(Math.imul(w, i % 2 === 0 ? keyA : keyB));
    let off = u32(Math.imul(rol16(w), i % 2 === 0 ? 0xef0569fb : 0xc31713db));
    if (i === 0) {
      term = u32(term + Math.imul(CS64_ADJUSTMENT0, factors[0]));
      off = u32(off + CS64_ADJUSTMENT1);
    }
    terms.push(term);
    offsets.push(off);
  }

  let swapAcc = 0;
  let swapLast = 0;
  let state = 0;
  let acc = 0;
  for (let i = 0; i < terms.length; i += 2) {
    const x = terms[i];
    const y = terms[i + 1];
    let t = rol16(u32(offsets[i] + x));
    let q = u32(Math.imul(t, 0x76f50f34));
    swapAcc = u32(swapAcc + u32(Math.imul(rol16(q), 0xc3efea97) + q));
    t = rol16(u32(offsets[i + 1] + y));
    q = u32(Math.imul(t, 0x1881ce3c));
    swapLast = u32(Math.imul(rol16(q), 0x35bd1ec9) + q);
    swapAcc = u32(swapAcc + swapLast);

    state = u32(Math.imul(state, keyA) + x);
    state = u32(Math.imul(rol16(state), 0xcf98b111));
    state = u32(Math.imul(rol16(state), 0x87085b9f));
    state = u32(Math.imul(rol16(state), 0x12ceb96d));
    state = u32(Math.imul(rol16(state), 0x257e1d83));
    acc = u32(acc + state);

    t = u32(Math.imul(state, keyB) + y);
    t = u32(Math.imul(rol16(t), 0xa27416f5));
    t = u32(Math.imul(rol16(t), 0xd38396ff));
    state = u32(Math.imul(rol16(u32(Math.imul(rol16(t), 0x7c932b89))), 0xbfa49f69));
    acc = u32(acc + state);
  }
  return [u32(swapLast ^ state), u32(swapAcc ^ acc)];
}

function bytesToUpperHex(bytes) {
  let out = "";
  for (let i = 0; i < bytes.length; i++) {
    out += bytes[i].toString(16).padStart(2, "0");
  }
  return out.toUpperCase();
}

export function generateSecMsGecV2(unixSeconds = Date.now() / 1000) {
  let ticks = Math.floor(unixSeconds) + WIN_EPOCH;
  ticks -= ticks % 300;
  // ticks * 1e7 fits safely in BigInt (exact integer formatting).
  const ticks100ns = BigInt(ticks) * 10000000n;
  const ascii = `${ticks100ns.toString()}${TRUSTED_CLIENT_TOKEN}`;
  const bytes = new TextEncoder().encode(ascii);
  const digest = sha256Digest(bytes);
  const [w0, w1] = cs64Digest(bytes, digest);
  const csBuf = new Uint8Array(8);
  const csDv = new DataView(csBuf.buffer);
  csDv.setUint32(0, w0, true);
  csDv.setUint32(4, w1, true);
  return `${bytesToUpperHex(csBuf)}-${bytesToUpperHex(digest)}`;
}

export function randomHex(byteLen = 16) {
  const buf = new Uint8Array(byteLen);
  crypto.getRandomValues(buf);
  return bytesToUpperHex(buf);
}

// Hey Muse 1.75C HK — Zero-credit-card Cloudflare Worker Cantonese TTS Relay.
// Supports both Microsoft Edge Neural TTS (free) and MiniMax t2a_v2 streaming
// (speech-2.8-turbo / speech-2.6-turbo / speech-02-turbo) via OpenAI-compatible
// POST /v1/audio/speech (MP3 streaming).

const DEFAULT_EDGE_VOICE = "zh-HK-HiuMaanNeural";
const DEFAULT_EDGE_PITCH = "+0Hz";
const DEFAULT_MINIMAX_MODEL = "speech-2.8-turbo";
const DEFAULT_MINIMAX_VOICE = "Cantonese_CuteGirl";
const MINIMAX_IO_URL = "https://api.minimax.io/v1/t2a_v2";
const MINIMAX_CN_URL = "https://api.minimaxi.com/v1/t2a_v2";
const MAX_TEXT_CHARS = 1200;

const EDGE_VOICE_ALIASES = {
  "": DEFAULT_EDGE_VOICE,
  alloy: DEFAULT_EDGE_VOICE,
  hiumaan: "zh-HK-HiuMaanNeural",
  female: "zh-HK-HiuMaanNeural",
  hiugaai: "zh-HK-HiuGaaiNeural",
  lively: "zh-HK-HiuGaaiNeural",
  cute: "zh-HK-HiuGaaiNeural",
  wanlung: "zh-HK-WanLungNeural",
  male: "zh-HK-WanLungNeural",
};

const MINIMAX_VOICE_ALIASES = {
  "": DEFAULT_MINIMAX_VOICE,
  alloy: DEFAULT_MINIMAX_VOICE,
  cutegirl: "Cantonese_CuteGirl",
  cute: "Cantonese_CuteGirl",
  gentle: "Cantonese_GentleLady",
  gentlelady: "Cantonese_GentleLady",
  kind: "Cantonese_KindWoman",
  kindwoman: "Cantonese_KindWoman",
  hostf: "Cantonese_ProfessionalHost (F)",
  hostm: "Cantonese_ProfessionalHost (M)",
  "cantonese_professionalhost（f）": "Cantonese_ProfessionalHost (F)",
  "cantonese_professionalhost（f)": "Cantonese_ProfessionalHost (F)",
  "cantonese_professionalhost(f)": "Cantonese_ProfessionalHost (F)",
  "cantonese_professionalhost（m）": "Cantonese_ProfessionalHost (M)",
  "cantonese_professionalhost（m)": "Cantonese_ProfessionalHost (M)",
  "cantonese_professionalhost(m)": "Cantonese_ProfessionalHost (M)",
  playful: "Cantonese_PlayfulMan",
  playfulman: "Cantonese_PlayfulMan",
};

const ALLOWED_EMOTIONS = new Set([
  "happy",
  "sad",
  "angry",
  "fearful",
  "disgusted",
  "surprised",
  "calm",
  "fluent",
  "neutral",
]);

export function resolveEdgeVoice(raw, fallback = DEFAULT_EDGE_VOICE) {
  if (typeof raw !== "string") return fallback;
  const v = raw.trim();
  const mapped = EDGE_VOICE_ALIASES[v.toLowerCase()];
  if (mapped) return mapped;
  return /^[A-Za-z0-9_-]{3,64}$/.test(v) ? v : fallback;
}

export function resolveMinimaxVoice(raw, fallback = DEFAULT_MINIMAX_VOICE) {
  if (typeof raw !== "string") return fallback;
  const v = raw.trim();
  const mapped = MINIMAX_VOICE_ALIASES[v.toLowerCase()];
  if (mapped) return mapped;
  if (v && v.length <= 96 && !/[\r\n]/.test(v)) return v;
  return fallback;
}

export function clampSpeed(raw) {
  const n = Number(raw);
  if (!Number.isFinite(n)) return 1.0;
  return Math.max(0.5, Math.min(2.0, n));
}

export function speedToRate(raw) {
  const pct = Math.round((clampSpeed(raw) - 1.0) * 100);
  return `${pct >= 0 ? "+" : ""}${pct}%`;
}

export function resolvePitch(raw, fallback = DEFAULT_EDGE_PITCH) {
  if (typeof raw === "string" && /^[+-]\d{1,2}Hz$/.test(raw.trim())) {
    return raw.trim();
  }
  return fallback;
}

export function isMinimaxModel(model) {
  const m = String(model || "").trim().toLowerCase();
  return m.startsWith("speech-") || m.startsWith("minimax");
}

export function parseMinimaxModel(rawModel, forceCn = false, fallback = DEFAULT_MINIMAX_MODEL) {
  let model = String(rawModel || "").trim();
  let cn = Boolean(forceCn);
  if (model.toLowerCase().endsWith("@cn")) {
    cn = true;
    model = model.slice(0, -3).trim();
  } else if (model.toLowerCase().endsWith("@io")) {
    cn = false;
    model = model.slice(0, -3).trim();
  }
  if (!model || ["minimax", "minimax-cn", "tts-1"].includes(model.toLowerCase())) {
    model = fallback;
  }
  return { model, endpoint: cn ? MINIMAX_CN_URL : MINIMAX_IO_URL };
}

export function formatEdgeVoiceName(shortOrFull) {
  const v = String(shortOrFull || DEFAULT_EDGE_VOICE).trim();
  const m = v.match(/^([a-z]{2,}(?:-[A-Z][a-z]{3})?)-([A-Z]{2,})-(.+Neural)$/);
  if (!m) return v;
  let [, lang, region, name] = m;
  const dash = name.indexOf("-");
  if (dash !== -1) {
    region = `${region}-${name.slice(0, dash)}`;
    name = name.slice(dash + 1);
  }
  return `Microsoft Server Speech Text to Speech Voice (${lang}-${region}, ${name})`;
}

export function formatEdgeDate(d = new Date()) {
  const days = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"];
  const months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"];
  const pad2 = (n) => String(n).padStart(2, "0");
  return (
    `${days[d.getUTCDay()]} ${months[d.getUTCMonth()]} ` +
    `${pad2(d.getUTCDate())} ${d.getUTCFullYear()} ` +
    `${pad2(d.getUTCHours())}:${pad2(d.getUTCMinutes())}:${pad2(d.getUTCSeconds())} ` +
    `GMT+0000 (Coordinated Universal Time)`
  );
}

export function escapeXml(s) {
  return String(s)
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&apos;");
}

export function hexToBytes(hex) {
  const clean = hex.trim();
  if (!clean || clean.length % 2 !== 0) return new Uint8Array(0);
  const out = new Uint8Array(clean.length / 2);
  for (let i = 0; i < out.length; i++) {
    out[i] = parseInt(clean.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

export function extractEdgeAudioPayload(buf) {
  const bytes = buf instanceof Uint8Array ? buf : new Uint8Array(buf);
  if (bytes.byteLength < 2) return null;
  const headerLen = (bytes[0] << 8) | bytes[1];
  if (2 + headerLen > bytes.byteLength) return null;
  const headerText = new TextDecoder().decode(bytes.subarray(2, 2 + headerLen));
  if (!/(?:^|\r\n)Path:audio(?:\r\n|$)/.test(headerText)) return null;
  return bytes.subarray(2 + headerLen);
}

function jsonResp(obj, status = 200) {
  return new Response(JSON.stringify(obj), {
    status,
    headers: { "Content-Type": "application/json; charset=utf-8", "Cache-Control": "no-store" },
  });
}

function extractBearer(request) {
  const auth = (request.headers.get("Authorization") || "").trim();
  if (auth.toLowerCase().startsWith("bearer ")) return auth.slice(7).trim();
  return "";
}

function timingSafeEqualStr(a, b) {
  const enc = new TextEncoder();
  const ba = enc.encode(a);
  const bb = enc.encode(b);
  if (ba.length !== bb.length) return false;
  let diff = 0;
  for (let i = 0; i < ba.length; i++) diff |= ba[i] ^ bb[i];
  return diff === 0;
}

export function createMinimaxSseToMp3Stream(upstreamBody) {
  const decoder = new TextDecoder();
  let buffer = "";
  let gotStreamChunk = false;

  return new ReadableStream({
    async start(controller) {
      const reader = upstreamBody.getReader();
      try {
        while (true) {
          const { value, done } = await reader.read();
          if (done) break;
          buffer += decoder.decode(value, { stream: true });
          let nl;
          while ((nl = buffer.indexOf("\n")) !== -1) {
            const line = buffer.slice(0, nl).trim();
            buffer = buffer.slice(nl + 1);
            if (!line.startsWith("data:")) continue;
            const dataStr = line.slice(5).trim();
            if (!dataStr || dataStr === "[DONE]") continue;
            const evt = JSON.parse(dataStr);
            const code = evt?.base_resp?.status_code;
            if (code !== undefined && code !== null && code !== 0) {
              throw new Error(`minimax error ${code}: ${evt?.base_resp?.status_msg || "unknown"}`);
            }
            const hexAudio = evt?.data?.audio;
            const status = evt?.data?.status;
            if (!hexAudio) continue;
            if (status === 1) {
              gotStreamChunk = true;
              const chunk = hexToBytes(hexAudio);
              if (chunk.byteLength > 0) controller.enqueue(chunk);
            } else if (!gotStreamChunk) {
              const chunk = hexToBytes(hexAudio);
              if (chunk.byteLength > 0) controller.enqueue(chunk);
            }
          }
        }
        controller.close();
      } catch (err) {
        controller.error(err);
      } finally {
        reader.releaseLock();
      }
    },
  });
}

async function handleMinimax(request, payload, text, env, forceCn = false) {
  const serverKey = String(env?.MINIMAX_API_KEY || "").trim();
  const relayKey = String(env?.RELAY_API_KEY || "").trim();
  const bearer = extractBearer(request);
  let key = "";
  if (serverKey) {
    if (relayKey && !timingSafeEqualStr(bearer, relayKey)) {
      return jsonResp({ error: "unauthorized" }, 401);
    }
    key = serverKey;
  } else {
    key = bearer;
  }
  if (!key) {
    return jsonResp(
      { error: "missing MiniMax API key in Authorization header or MINIMAX_API_KEY secret" },
      401
    );
  }

  const { model, endpoint } = parseMinimaxModel(
    payload.model,
    forceCn || env?.MINIMAX_CN === "1",
    env?.DEFAULT_MINIMAX_MODEL || DEFAULT_MINIMAX_MODEL
  );
  const voice = resolveMinimaxVoice(
    payload.voice,
    env?.DEFAULT_MINIMAX_VOICE || DEFAULT_MINIMAX_VOICE
  );
  const speed = clampSpeed(payload.speed ?? 1.0);

  const voiceSetting = { voice_id: voice, speed, vol: 1.0, pitch: 0 };
  if (typeof payload.emotion === "string" && ALLOWED_EMOTIONS.has(payload.emotion.trim())) {
    voiceSetting.emotion = payload.emotion.trim();
  }

  const mmBody = {
    model,
    text,
    stream: true,
    stream_options: { exclude_aggregated_audio: true },
    language_boost: "Chinese,Yue",
    voice_setting: voiceSetting,
    audio_setting: {
      sample_rate: 32000,
      bitrate: 64000,
      format: "mp3",
      channel: 1,
    },
    output_format: "hex",
  };

  const upstream = await fetch(endpoint, {
    method: "POST",
    headers: {
      Authorization: `Bearer ${key}`,
      "Content-Type": "application/json",
    },
    body: JSON.stringify(mmBody),
  });

  if (!upstream.ok) {
    return jsonResp({ error: `minimax http ${upstream.status}` }, 502);
  }

  const ct = (upstream.headers.get("Content-Type") || "").toLowerCase();
  if (ct.includes("text/event-stream") && upstream.body) {
    const mp3Stream = createMinimaxSseToMp3Stream(upstream.body);
    return new Response(mp3Stream, {
      status: 200,
      headers: {
        "Content-Type": "audio/mpeg",
        "Cache-Control": "no-store",
      },
    });
  }

  // Non-streaming JSON fallback
  const obj = await upstream.json();
  const code = obj?.base_resp?.status_code;
  if (code !== undefined && code !== null && code !== 0) {
    return jsonResp(
      { error: `minimax error ${code}: ${obj?.base_resp?.status_msg || "unknown"}` },
      502
    );
  }
  const hexAudio = obj?.data?.audio;
  if (!hexAudio) return jsonResp({ error: "empty minimax audio" }, 502);
  return new Response(hexToBytes(hexAudio), {
    status: 200,
    headers: {
      "Content-Type": "audio/mpeg",
      "Cache-Control": "no-store",
    },
  });
}

const MT_ENDPOINT_URL = "https://dev.microsofttranslator.com/apps/endpoint?api-version=1.0";
const MT_SECRET_B64 =
  "oik6PdDdMnOXemTbwvMn9de/h9lFnfBaCWbGMMZqqoSaQaqUOqjVGm5NqsmjcBI1x+sS9ugjB55HEJWRiFXYFw==";
const MT_REFRESH_MARGIN_SEC = 300;
let mtTokenCache = { endpoint: null, expiredAt: 0 };

function b64ToBytes(b64) {
  const bin = atob(b64);
  const out = new Uint8Array(bin.length);
  for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
  return out;
}

function bytesToB64(bytes) {
  let s = "";
  for (let i = 0; i < bytes.length; i++) s += String.fromCharCode(bytes[i]);
  return btoa(s);
}

function formatRfc1123Lower(d = new Date()) {
  return d.toUTCString().toLowerCase();
}

export async function signTranslatorEndpoint(urlStr = MT_ENDPOINT_URL, now = new Date()) {
  const hostPath = urlStr.split("://")[1];
  const encodedUrl = encodeURIComponent(hostPath);
  const uid = randomHex(16).toLowerCase();
  const formattedDate = formatRfc1123Lower(now);
  const toSign = `MSTranslatorAndroidApp${encodedUrl}${formattedDate}${uid}`.toLowerCase();
  const cryptoKey = await crypto.subtle.importKey(
    "raw",
    b64ToBytes(MT_SECRET_B64),
    { name: "HMAC", hash: { name: "SHA-256" } },
    false,
    ["sign"]
  );
  const sigBuf = await crypto.subtle.sign("HMAC", cryptoKey, new TextEncoder().encode(toSign));
  const sigB64 = bytesToB64(new Uint8Array(sigBuf));
  return `MSTranslatorAndroidApp::${sigB64}::${formattedDate}::${uid}`;
}

async function getTranslatorEndpoint() {
  const nowSec = Date.now() / 1000;
  if (mtTokenCache.endpoint && mtTokenCache.expiredAt > nowSec + MT_REFRESH_MARGIN_SEC) {
    return mtTokenCache.endpoint;
  }
  const resp = await fetch(MT_ENDPOINT_URL, {
    method: "POST",
    headers: {
      "Accept-Language": "zh-HK",
      "X-ClientVersion": "4.0.530a 5fe1dc6c",
      "X-UserId": "0f04d16a175c411e",
      "X-HomeGeographicRegion": "zh-HK",
      "X-ClientTraceId": randomHex(16).toLowerCase(),
      "X-MT-Signature": await signTranslatorEndpoint(MT_ENDPOINT_URL),
      "User-Agent": "okhttp/4.5.0",
      "Content-Type": "application/json; charset=utf-8",
      "Content-Length": "0",
    },
  });
  if (!resp.ok) {
    throw new Error(`mt endpoint http ${resp.status}`);
  }
  const data = await resp.json();
  if (!data?.r || !data?.t) {
    throw new Error("mt endpoint missing region or token");
  }
  let exp = nowSec + 540;
  try {
    const payloadB64 = data.t.split(".")[1].replaceAll("-", "+").replaceAll("_", "/");
    const pad = "=".repeat((4 - (payloadB64.length % 4)) % 4);
    const jwt = JSON.parse(atob(payloadB64 + pad));
    if (typeof jwt?.exp === "number") exp = jwt.exp;
  } catch {}
  mtTokenCache = { endpoint: data, expiredAt: exp };
  return data;
}

export function buildTranslatorSsml(text, voice, rate, pitch) {
  const prosodyPitch = /^[+-]\d{1,2}%$/.test(String(pitch || "")) ? pitch : "+0%";
  return (
    `<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='zh-HK'>` +
    `<voice name='${escapeXml(voice)}'>` +
    `<prosody rate='${escapeXml(rate)}' pitch='${escapeXml(prosodyPitch)}'>` +
    `${escapeXml(text)}` +
    `</prosody></voice></speak>`
  );
}

async function synthesizeViaTranslatorHttps(text, voice, rate, pitch) {
  const ep = await getTranslatorEndpoint();
  const url = `https://${ep.r}.tts.speech.microsoft.com/cognitiveservices/v1`;
  const ssml = buildTranslatorSsml(text, voice, rate, pitch);
  const resp = await fetch(url, {
    method: "POST",
    headers: {
      Authorization: ep.t,
      "Content-Type": "application/ssml+xml",
      "User-Agent": "okhttp/4.5.0",
      "X-Microsoft-OutputFormat": "audio-24khz-48kbitrate-mono-mp3",
    },
    body: ssml,
  });
  if (!resp.ok) {
    if (resp.status === 401 || resp.status === 403) {
      mtTokenCache = { endpoint: null, expiredAt: 0 };
    }
    throw new Error(`mt tts http ${resp.status}`);
  }
  const buf = new Uint8Array(await resp.arrayBuffer());
  if (buf.byteLength === 0) {
    throw new Error("mt tts returned 0 bytes");
  }
  return buf;
}

async function handleEdge(request, payload, text, env) {
  const relayKey = String(env?.RELAY_API_KEY || "").trim();
  if (relayKey) {
    const token = extractBearer(request);
    if (!timingSafeEqualStr(token, relayKey)) {
      return jsonResp({ error: "unauthorized" }, 401);
    }
  }

  const voice = resolveEdgeVoice(payload.voice, env?.DEFAULT_EDGE_VOICE || DEFAULT_EDGE_VOICE);
  const rate = speedToRate(payload.speed ?? 1.0);
  const pitch = resolvePitch(payload.pitch, env?.DEFAULT_EDGE_PITCH || DEFAULT_EDGE_PITCH);

  // Primary path on Cloudflare Workers: pure HTTPS POST to Microsoft Speech (no WS ASN block).
  let httpsErr = "";
  try {
    const mp3 = await synthesizeViaTranslatorHttps(text, voice, rate, payload.pitch);
    return new Response(mp3, {
      status: 200,
      headers: {
        "Content-Type": "audio/mpeg",
        "Content-Length": String(mp3.byteLength),
        "Cache-Control": "no-store",
      },
    });
  } catch (err) {
    httpsErr = err instanceof Error ? err.message : String(err);
  }

  // Fallback path: Edge ReadAloud WebSocket.
  const connId = randomHex(16).toLowerCase();
  const secMsGec = generateSecMsGecV2();
  const wsUrl =
    `${EDGE_WSS_BASE}&ConnectionId=${connId}` +
    `&Sec-MS-GEC=${secMsGec}&Sec-MS-GEC-Version=${SEC_MS_GEC_VERSION}`;

  const wsResp = await fetch(wsUrl, {
    headers: {
      Upgrade: "websocket",
      Pragma: "no-cache",
      "Cache-Control": "no-cache",
      Origin: "chrome-extension://jdiccldimpdaibmpdkjnbmckianbfold",
      "User-Agent":
        `Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 ` +
        `(KHTML, like Gecko) Chrome/${CHROMIUM_MAJOR_VERSION}.0.0.0 Safari/537.36 ` +
        `Edg/${CHROMIUM_MAJOR_VERSION}.0.0.0`,
      "Accept-Language": "en-US,en;q=0.9",
      Cookie: `muid=${randomHex(16)};`,
    },
  });

  const ws = wsResp.webSocket;
  if (!ws) {
    return jsonResp(
      { error: `edge websocket upgrade failed (status ${wsResp.status})` },
      502
    );
  }
  ws.accept();

  const dateStr = formatEdgeDate();
  const fullVoice = formatEdgeVoiceName(voice);
  const configMsg =
    `X-Timestamp:${dateStr}\r\n` +
    `Content-Type:application/json; charset=utf-8\r\n` +
    `Path:speech.config\r\n\r\n` +
    `{"context":{"synthesis":{"audio":{"metadataoptions":{"sentenceBoundaryEnabled":"true","wordBoundaryEnabled":"false"},"outputFormat":"audio-24khz-48kbitrate-mono-mp3"}}}}\r\n`;

  const ssml =
    `<speak version='1.0' xmlns='http://www.w3.org/2001/10/synthesis' xml:lang='en-US'>` +
    `<voice name='${escapeXml(fullVoice)}'>` +
    `<prosody pitch='${escapeXml(pitch)}' rate='${escapeXml(rate)}' volume='+0%'>` +
    `${escapeXml(text)}` +
    `</prosody></voice></speak>`;

  const ssmlMsg =
    `X-RequestId:${randomHex(16).toLowerCase()}\r\n` +
    `Content-Type:application/ssml+xml\r\n` +
    `X-Timestamp:${dateStr}Z\r\n` +
    `Path:ssml\r\n\r\n` +
    ssml;

  const { audioBytes, diag } = await new Promise((resolve) => {
    const chunks = [];
    let totalLen = 0;
    let settled = false;
    const txtPaths = [];
    let binCount = 0;
    let closeCode = null;
    let closeReason = "";
    let errMsg = "";

    const finish = () => {
      if (settled) return;
      settled = true;
      clearTimeout(timer);
      try {
        ws.close();
      } catch {}
      const merged = new Uint8Array(totalLen);
      let off = 0;
      for (const c of chunks) {
        merged.set(c, off);
        off += c.byteLength;
      }
      resolve({
        audioBytes: merged,
        diag: { closeCode, closeReason, txtPaths, binCount, errMsg, fullVoice, rate, pitch },
      });
    };

    const timer = setTimeout(() => {
      errMsg = "timeout";
      finish();
    }, 20000);

    ws.addEventListener("message", (event) => {
      if (settled) return;
      if (typeof event.data === "string") {
        const m = event.data.match(/Path:([^\r\n]+)/);
        if (m && txtPaths.length < 10) txtPaths.push(m[1].trim());
        if (event.data.includes("Path:turn.end")) {
          finish();
        }
        return;
      }
      binCount++;
      const audio = extractEdgeAudioPayload(event.data);
      if (audio && audio.byteLength > 0) {
        const copy = new Uint8Array(audio);
        chunks.push(copy);
        totalLen += copy.byteLength;
      }
    });

    ws.addEventListener("close", (ev) => {
      closeCode = ev?.code ?? null;
      closeReason = String(ev?.reason || "");
      finish();
    });

    ws.addEventListener("error", () => {
      errMsg = "ws_error";
      finish();
    });

    ws.send(configMsg);
    ws.send(ssmlMsg);
  });

  if (audioBytes.byteLength === 0) {
    return jsonResp({ error: "edge returned 0 audio bytes", httpsErr, diag }, 502);
  }

  return new Response(audioBytes, {
    status: 200,
    headers: {
      "Content-Type": "audio/mpeg",
      "Content-Length": String(audioBytes.byteLength),
      "Cache-Control": "no-store",
    },
  });
}

export default {
  async fetch(request, env) {
    const url = new URL(request.url);
    const path = url.pathname;

    if (request.method === "GET" && (path === "/" || path === "/health")) {
      return jsonResp({
        ok: true,
        service: "hey-muse-hk-tts-worker",
        version: "2026-12-27-v4",
        backends: ["edge", "minimax"],
        edge_voices: [
          "zh-HK-HiuMaanNeural",
          "zh-HK-HiuGaaiNeural",
          "zh-HK-WanLungNeural",
        ],
        minimax_voices: [
          "Cantonese_CuteGirl",
          "Cantonese_GentleLady",
          "Cantonese_KindWoman",
          "Cantonese_ProfessionalHost (F)",
          "Cantonese_PlayfulMan",
          "Cantonese_ProfessionalHost (M)",
        ],
      });
    }

    if (request.method !== "POST") {
      return jsonResp({ error: "method not allowed" }, 405);
    }

    const routes = {
      "/v1/audio/speech": "auto",
      "/edge/v1/audio/speech": "edge",
      "/minimax/v1/audio/speech": "minimax",
      "/minimax-cn/v1/audio/speech": "minimax-cn",
    };
    const forced = routes[path];
    if (!forced) {
      return jsonResp({ error: "not found" }, 404);
    }

    let payload;
    try {
      payload = await request.json();
    } catch {
      return jsonResp({ error: "invalid json" }, 400);
    }
    if (!payload || typeof payload !== "object") {
      return jsonResp({ error: "json body must be an object" }, 400);
    }
    if (typeof payload.input !== "string" || !payload.input.trim()) {
      return jsonResp({ error: "missing input text" }, 400);
    }
    const text = payload.input.trim().slice(0, MAX_TEXT_CHARS);

    if (forced === "minimax") return handleMinimax(request, payload, text, env, false);
    if (forced === "minimax-cn") return handleMinimax(request, payload, text, env, true);
    if (forced === "edge") return handleEdge(request, payload, text, env);
    if (isMinimaxModel(payload.model)) return handleMinimax(request, payload, text, env, false);
    return handleEdge(request, payload, text, env);
  },
};
